idf_component_register(
    SRCS "svx_reflector.c"
    INCLUDE_DIRS "."
    REQUIRES lwip mbedtls svx_config svx_radio svx_wire
)
