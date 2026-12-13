idf_component_register(
    SRCS "svx_network.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_event esp_netif
)
