idf_component_register(
    SRCS "main.c"
         "cc_ui.c"
         "cc_ble.c"
         "cc_cmd.c"
         "cc_rxbuf.c"
    INCLUDE_DIRS "."
    REQUIRES bsp bt esp_timer nvs_flash
)
