/*
 * OpenSVX - serial console (esp_console)
 *
 * Commands are intentionally small: diagnostics and live settings. The web
 * UI remains the primary configuration interface.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_console.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cli.h"
#include "opensvx.h"
#include "reflector.h"
#include "sa818.h"
#include "settings.h"
#include "wifi_mgr.h"

static const char *TAG = OSVX_TAG;

static int cmd_status(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    reflector_status_t st;
    reflector_get_status(&st);
    char ip[20];
    wifi_mgr_ip(ip, sizeof(ip));

    printf("board    : %s (%s)\n", settings_board()->variant,
           settings_board()->name);
    printf("callsign : %s\n", settings_get()->callsign);
    printf("wifi     : %s%s ip=%s rssi=%d\n",
           wifi_mgr_is_ap() ? "AP" : (wifi_mgr_is_connected() ? "STA" : "down"),
           wifi_mgr_is_ap() ? "" : "", ip, wifi_mgr_rssi());
    printf("reflector: %s:%u state=%s tg=%u nodes=%d\n",
           settings_get()->server, settings_get()->port, st.state,
           (unsigned)st.tg, st.nodes);
    printf("auth     : %s  sa818: %s\n",
           st.authenticated ? "ok" : "no", sa818_present() ? "yes" : "no");
    printf("heap     : %u bytes\n", (unsigned)esp_get_free_heap_size());
    return 0;
}

static int cmd_tg(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: tg <number> (current %u)\n", (unsigned)settings_get()->tg);
        return 1;
    }
    uint32_t tg = (uint32_t)strtoul(argv[1], NULL, 10);
    if (tg == 0) {
        printf("invalid TG\n");
        return 1;
    }
    settings_mut()->tg = tg;
    settings_save();
    reflector_select_tg(tg);
    printf("TG set to %u\n", (unsigned)tg);
    return 0;
}

static int cmd_volume(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: volume <0..100> (current %d)\n", settings_get()->volume);
        return 1;
    }
    int v = atoi(argv[1]);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    settings_mut()->volume = v;
    settings_save();
    sa818_set_volume(v / 12 + 1);
    printf("volume set to %d\n", v);
    return 0;
}

static int cmd_callsign(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: callsign <CALL> (current \"%s\")\n", settings_get()->callsign);
        return 1;
    }
    snprintf(settings_mut()->callsign, sizeof(settings_get()->callsign), "%s",
             argv[1]);
    settings_save();
    reflector_restart();
    printf("callsign set to %s\n", settings_get()->callsign);
    return 0;
}

static int cmd_board(int argc, char **argv)
{
    if (argc < 2) {
        printf("current board: %s (reboot after change)\n",
               settings_get()->board);
        for (int i = 0; i < osvx_board_count(); i++) {
            const osvx_board_t *b = osvx_board_at(i);
            printf("  %-14s %s\n", b->name, b->variant);
        }
        return 0;
    }
    if (osvx_board_by_name(argv[1]) == osvx_board_default() &&
        strcmp(argv[1], "generic") != 0 && strcmp(argv[1], "auto") != 0) {
        printf("unknown board \"%s\"\n", argv[1]);
        return 1;
    }
    snprintf(settings_mut()->board, sizeof(settings_get()->board), "%s", argv[1]);
    settings_save();
    printf("board set to %s, reboot required\n", argv[1]);
    return 0;
}

static int cmd_monitor(int argc, char **argv)
{
    osvx_config_t *cfg = settings_mut();

    if (argc < 2) {
        printf("monitor:");
        for (int i = 0; i < cfg->monitor_count; i++) {
            printf(" %u", (unsigned)cfg->monitor[i]);
        }
        printf("\n");
        return 0;
    }

    cfg->monitor_count = 0;
    for (int i = 1; i < argc && cfg->monitor_count < OSVX_MAX_MONITOR; i++) {
        uint32_t tg = (uint32_t)strtoul(argv[i], NULL, 10);
        if (tg > 0) {
            cfg->monitor[cfg->monitor_count++] = tg;
        }
    }
    settings_save();
    reflector_set_monitor(cfg->monitor, cfg->monitor_count);
    printf("monitor list updated (%d TGs)\n", cfg->monitor_count);
    return 0;
}

static int cmd_server(int argc, char **argv)
{
    osvx_config_t *cfg = settings_mut();

    if (argc < 2) {
        printf("reflector: %s:%u\n", cfg->server, (unsigned)cfg->port);
        return 0;
    }

    char host[sizeof(cfg->server)];
    snprintf(host, sizeof(host), "%s", argv[1]);
    uint16_t port = cfg->port;

    char *colon = strrchr(host, ':');
    if (colon != NULL) {
        *colon = '\0';
        int p = atoi(colon + 1);
        if (p > 0 && p < 65536) {
            port = (uint16_t)p;
        }
    }

    snprintf(cfg->server, sizeof(cfg->server), "%s", host);
    cfg->port = port;
    settings_save();
    reflector_restart();
    printf("reflector set to %s:%u\n", cfg->server, (unsigned)cfg->port);
    return 0;
}

static int cmd_authkey(int argc, char **argv)
{
    osvx_config_t *cfg = settings_mut();

    if (argc < 2) {
        printf("auth key is %s\n", cfg->auth_key[0] ? "set" : "empty");
        return 0;
    }
    snprintf(cfg->auth_key, sizeof(cfg->auth_key), "%s", argv[1]);
    settings_save();
    reflector_restart();
    printf("auth key updated\n");
    return 0;
}

static int cmd_wifi(int argc, char **argv)
{
    osvx_config_t *cfg = settings_mut();

    if (argc < 2) {
        printf("wifi: ssid=\"%s\" %s\n", cfg->wifi_ssid,
               cfg->wifi_ssid[0] ? "configured" : "not configured");
        return 0;
    }
    snprintf(cfg->wifi_ssid, sizeof(cfg->wifi_ssid), "%s", argv[1]);
    snprintf(cfg->wifi_pass, sizeof(cfg->wifi_pass), "%s",
             argc > 2 ? argv[2] : "");
    settings_save();
    esp_err_t err = wifi_mgr_connect(cfg->wifi_ssid, cfg->wifi_pass);
    printf("wifi connect: %s\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_ap(int argc, char **argv)
{
    osvx_config_t *cfg = settings_mut();

    if (argc < 2) {
        printf("ap: ssid=\"%s\" pass=\"%s\" fallback=%s\n",
               cfg->ap_ssid, cfg->ap_pass, cfg->ap_fallback ? "on" : "off");
        return 0;
    }
    snprintf(cfg->ap_ssid, sizeof(cfg->ap_ssid), "%s", argv[1]);
    if (argc > 2) {
        if (strlen(argv[2]) < 8) {
            printf("AP password must be at least 8 characters\n");
            return 1;
        }
        snprintf(cfg->ap_pass, sizeof(cfg->ap_pass), "%s", argv[2]);
    }
    settings_save();
    printf("ap updated, reboot to apply\n");
    return 0;
}

static int cmd_webpass(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: webpass <new password, min 6 chars>\n");
        return 1;
    }
    esp_err_t err = settings_web_set_password(NULL, argv[1]);
    printf("web password: %s\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_sa818(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (!sa818_present()) {
        printf("SA818/SA868 not detected\n");
        return 1;
    }
    esp_err_t err = sa818_apply();
    printf("sa818 apply: %s\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_save(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    esp_err_t err = settings_save();
    printf("save: %s\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_reboot(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printf("rebooting...\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return 0;
}

static int cmd_factory(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    settings_factory_reset();
    printf("NVS erased, rebooting...\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return 0;
}

static const esp_console_cmd_t s_cmds[] = {
    { .command = "status",   .help = "Show device status",        .func = cmd_status },
    { .command = "tg",       .help = "Get/set talkgroup",         .func = cmd_tg,     .hint = "<n>" },
    { .command = "monitor",  .help = "Set monitored talkgroups",  .func = cmd_monitor,.hint = "[n ...]" },
    { .command = "volume",   .help = "Get/set audio volume",      .func = cmd_volume, .hint = "<0..100>" },
    { .command = "callsign", .help = "Set callsign",              .func = cmd_callsign,.hint = "<CALL>" },
    { .command = "board",    .help = "List or select board",      .func = cmd_board,  .hint = "[profile]" },
    { .command = "server",   .help = "Get/set reflector address", .func = cmd_server, .hint = "[host[:port]]" },
    { .command = "authkey",  .help = "Set reflector auth key",    .func = cmd_authkey,.hint = "[key]" },
    { .command = "wifi",     .help = "Set Wi-Fi credentials",     .func = cmd_wifi,   .hint = "<ssid> [pass]" },
    { .command = "webpass",  .help = "Set web UI password",       .func = cmd_webpass,.hint = "<pass>" },
    { .command = "ap",       .help = "Show/set recovery AP",       .func = cmd_ap,     .hint = "[ssid] [pass]" },
    { .command = "sa818",    .help = "Re-apply radio settings",   .func = cmd_sa818 },
    { .command = "save",     .help = "Save configuration",        .func = cmd_save },
    { .command = "reboot",   .help = "Restart the device",        .func = cmd_reboot },
    { .command = "factory",  .help = "Erase settings and reboot", .func = cmd_factory },
};

static void cli_task(void *arg)
{
    (void)arg;

    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "opensvx>";
    repl_cfg.max_cmdline_length = 200;

    esp_console_dev_uart_config_t uart_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_uart(&uart_cfg, &repl_cfg, &repl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "console init failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    esp_console_register_help_command();
    for (size_t i = 0; i < sizeof(s_cmds) / sizeof(s_cmds[0]); i++) {
        esp_console_cmd_register(&s_cmds[i]);
    }

    ESP_LOGI(TAG, "console ready, type \"help\"");
    esp_console_start_repl(repl);
    vTaskDelete(NULL);
}

esp_err_t cli_init(void)
{
    if (xTaskCreate(cli_task, "cli", 6144, NULL, 2, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
