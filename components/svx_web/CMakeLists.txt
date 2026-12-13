idf_component_register(
    SRCS "svx_web.c"
    INCLUDE_DIRS "."
    REQUIRES esp_http_server app_update esp_partition esp_system svx_config svx_network svx_reflector svx_radio
)
