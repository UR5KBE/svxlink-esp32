/*
 * OpenSVX - status display
 *
 * Minimal SPI driver for ILI9341 (240x320) and ST7735 (128x160). Only the
 * commands needed for a status screen are implemented: init, fill, text.
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "display.h"
#include "opensvx.h"
#include "reflector.h"
#include "settings.h"
#include "wifi_mgr.h"

static const char *TAG = OSVX_TAG;

extern const unsigned char osvx_font5x7[];

#define LCD_W_DEFAULT 240
#define LCD_H_DEFAULT 320
#define LCD_W_MAX     480
#define COLOR_BG      0x0000
#define COLOR_FG      0x07E0
#define COLOR_DIM     0x8410
#define COLOR_TX      0xF800

static spi_device_handle_t s_spi;
static int s_dc = -1;
static int s_rst = -1;
static int s_bl = -1;
static int s_w;
static int s_h;
static int s_type;
static bool s_ready;
static TaskHandle_t s_task;
static volatile bool s_run;

static void lcd_cmd(uint8_t cmd)
{
    gpio_set_level((gpio_num_t)s_dc, 0);
    spi_transaction_t t = { .length = 8, .tx_buffer = &cmd };
    spi_device_polling_transmit(s_spi, &t);
}

static void lcd_data(const uint8_t *data, size_t len)
{
    if (len == 0) {
        return;
    }
    gpio_set_level((gpio_num_t)s_dc, 1);
    spi_transaction_t t = { .length = len * 8, .tx_buffer = data };
    spi_device_transmit(s_spi, &t);
}

static void lcd_data8(uint8_t v)
{
    lcd_data(&v, 1);
}

static void lcd_reset(void)
{
    if (s_rst < 0) {
        return;
    }
    gpio_set_level((gpio_num_t)s_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level((gpio_num_t)s_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
}

static void lcd_window(int x0, int y0, int x1, int y1)
{
    uint8_t buf[4];
    lcd_cmd(0x2A);
    buf[0] = (uint8_t)(x0 >> 8); buf[1] = (uint8_t)x0;
    buf[2] = (uint8_t)(x1 >> 8); buf[3] = (uint8_t)x1;
    lcd_data(buf, 4);
    lcd_cmd(0x2B);
    buf[0] = (uint8_t)(y0 >> 8); buf[1] = (uint8_t)y0;
    buf[2] = (uint8_t)(y1 >> 8); buf[3] = (uint8_t)y1;
    lcd_data(buf, 4);
    lcd_cmd(0x2C);
}

static void lcd_fill(int x0, int y0, int x1, int y1, uint16_t color)
{
    if (x1 >= s_w) x1 = s_w - 1;
    if (y1 >= s_h) y1 = s_h - 1;
    if (x0 > x1 || y0 > y1) {
        return;
    }
    lcd_window(x0, y0, x1, y1);

    static uint8_t line[LCD_W_MAX * 2];
    int px = x1 - x0 + 1;
    if (px > LCD_W_MAX) px = LCD_W_MAX;
    for (int i = 0; i < px; i++) {
        line[i * 2] = (uint8_t)(color >> 8);
        line[i * 2 + 1] = (uint8_t)color;
    }
    for (int y = y0; y <= y1; y++) {
        lcd_data(line, (size_t)px * 2);
    }
}

static void lcd_char(int x, int y, char ch, int scale, uint16_t color)
{
    if ((unsigned char)ch < 32 || (unsigned char)ch > 126) {
        ch = '?';
    }
    const unsigned char *glyph = &osvx_font5x7[(unsigned char)ch * 5];

    int cw = 5 * scale;
    int chh = 8 * scale;
    if (x + cw >= s_w || y + chh >= s_h) {
        return;
    }

    static uint8_t block[16 * 16 * 2];
    if (cw * chh * 2 > (int)sizeof(block)) {
        return;
    }

    int idx = 0;
    for (int row = 0; row < 8; row++) {
        for (int sy = 0; sy < scale; sy++) {
            for (int col = 0; col < 5; col++) {
                bool on = (glyph[col] >> row) & 1;
                uint16_t c = on ? color : COLOR_BG;
                for (int sx = 0; sx < scale; sx++) {
                    block[idx++] = (uint8_t)(c >> 8);
                    block[idx++] = (uint8_t)c;
                }
            }
        }
    }
    lcd_window(x, y, x + cw - 1, y + chh - 1);
    lcd_data(block, (size_t)idx);
}

static void lcd_text(int x, int y, const char *text, int scale, uint16_t color)
{
    int cw = 6 * scale;
    for (const char *p = text; *p; p++) {
        if (x + 5 * scale >= s_w) {
            break;
        }
        lcd_char(x, y, *p, scale, color);
        x += cw;
    }
}

static void lcd_init_panel(void)
{
    lcd_reset();

    if (s_type == 1) {
        static const uint8_t init_cmds[] = {
            0xEF, 3, 0x03, 0x80, 0x02,
            0xCF, 3, 0x00, 0xC1, 0x30,
            0xED, 4, 0x64, 0x03, 0x12, 0x81,
            0xE8, 3, 0x85, 0x00, 0x78,
            0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02,
            0xF7, 1, 0x20,
            0xEA, 2, 0x00, 0x00,
            0xC0, 1, 0x23,
            0xC1, 1, 0x10,
            0xC5, 2, 0x3E, 0x28,
            0xC7, 1, 0x86,
            0x36, 1, 0x48,
            0x3A, 1, 0x55,
            0xB1, 2, 0x00, 0x18,
            0xB6, 3, 0x08, 0x82, 0x27,
            0x26, 1, 0x01,
            0xE0, 15, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1,
                      0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00,
            0xE1, 15, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1,
                      0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F,
        };
        for (size_t i = 0; i < sizeof(init_cmds);) {
            uint8_t cmd = init_cmds[i++];
            uint8_t n = init_cmds[i++];
            lcd_cmd(cmd);
            lcd_data(&init_cmds[i], n);
            i += n;
        }
        lcd_cmd(0x11);
        vTaskDelay(pdMS_TO_TICKS(120));
        lcd_cmd(0x29);
    } else {
        lcd_cmd(0x01);
        vTaskDelay(pdMS_TO_TICKS(150));
        lcd_cmd(0x11);
        vTaskDelay(pdMS_TO_TICKS(120));
        lcd_cmd(0x3A);
        lcd_data8(0x05);
        lcd_cmd(0x36);
        lcd_data8(0x00);
        lcd_cmd(0x29);
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    lcd_fill(0, 0, s_w - 1, s_h - 1, COLOR_BG);
}

static void display_task(void *arg)
{
    (void)arg;
    char line[48];

    lcd_fill(0, 0, s_w - 1, s_h - 1, COLOR_BG);
    int y = 4;
    lcd_text(4, y, "OpenSVX " OSVX_VERSION, 2, COLOR_FG);
    y += 24;

    while (s_run) {
        reflector_status_t st;
        reflector_get_status(&st);
        char ip[20];
        wifi_mgr_ip(ip, sizeof(ip));

        lcd_fill(0, y, s_w - 1, s_h - 1, COLOR_BG);
        int ty = y;

        snprintf(line, sizeof(line), "%s", settings_device_id());
        lcd_text(4, ty, line, 1, COLOR_DIM);
        ty += 12;

        snprintf(line, sizeof(line), "%s", settings_get()->callsign[0] ?
                 settings_get()->callsign : "(no callsign)");
        lcd_text(4, ty, line, 2, COLOR_FG);
        ty += 24;

        snprintf(line, sizeof(line), "TG: %u", (unsigned)settings_get()->tg);
        lcd_text(4, ty, line, 2, COLOR_FG);
        ty += 24;

        snprintf(line, sizeof(line), "Net: %s", st.state);
        lcd_text(4, ty, line, 1, st.authenticated ? COLOR_FG : COLOR_DIM);
        ty += 12;

        snprintf(line, sizeof(line), "IP: %s", ip);
        lcd_text(4, ty, line, 1, COLOR_DIM);
        ty += 12;

        if (st.remote_tx) {
            snprintf(line, sizeof(line), "RX: %.12s", st.talker);
            lcd_text(4, ty, line, 2, COLOR_TX);
        } else {
            lcd_text(4, ty, "RX: idle", 1, COLOR_DIM);
        }
        ty += 20;

        snprintf(line, sizeof(line), "Nodes: %d", st.nodes);
        lcd_text(4, ty, line, 1, COLOR_DIM);

        vTaskDelay(pdMS_TO_TICKS(1500));
    }
    vTaskDelete(NULL);
}

esp_err_t display_init(void)
{
    const osvx_config_t *cfg = settings_get();
    s_type = cfg->disp_type;

    if (s_type == 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (cfg->disp_sck < 0 || cfg->disp_mosi < 0 || cfg->disp_dc < 0) {
        ESP_LOGW(TAG, "display enabled but pins are not set");
        return ESP_ERR_INVALID_ARG;
    }

    s_w = cfg->disp_w > 0 ? cfg->disp_w : LCD_W_DEFAULT;
    s_h = cfg->disp_h > 0 ? cfg->disp_h : LCD_H_DEFAULT;
    s_dc = cfg->disp_dc;
    s_rst = cfg->disp_rst;
    s_bl = cfg->disp_bl;

    gpio_config_t io = {
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
        .pin_bit_mask = (1ULL << s_dc),
    };
    if (s_rst >= 0) io.pin_bit_mask |= 1ULL << s_rst;
    if (s_bl >= 0) io.pin_bit_mask |= 1ULL << s_bl;
    gpio_config(&io);

    if (s_bl >= 0) {
        gpio_set_level((gpio_num_t)s_bl, 1);
    }

    spi_bus_config_t bus = {
        .mosi_io_num = cfg->disp_mosi,
        .miso_io_num = -1,
        .sclk_io_num = cfg->disp_sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus: %s", esp_err_to_name(err));
        return err;
    }

    spi_device_interface_config_t dev = {
        .clock_speed_hz = 20 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = cfg->disp_cs,
        .queue_size = 4,
    };
    err = spi_bus_add_device(SPI2_HOST, &dev, &s_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI device: %s", esp_err_to_name(err));
        return err;
    }

    lcd_init_panel();
    s_ready = true;
    ESP_LOGI(TAG, "display %s %dx%d initialized",
             s_type == 1 ? "ILI9341" : "ST7735", s_w, s_h);
    return ESP_OK;
}

void display_start(void)
{
    if (!s_ready || s_task != NULL) {
        return;
    }
    s_run = true;
    xTaskCreate(display_task, "display", 4096, NULL, 2, &s_task);
}

void display_stop(void)
{
    s_run = false;
    s_task = NULL;
}

bool display_present(void)
{
    return s_ready;
}
