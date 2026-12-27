# The TC358762 driver rides MIPI-DSI (esp_lcd_mipi_dsi.h), which only exists on
# DSI-capable SoCs; gate the sources so WiFi-only targets (esp32/s3...) still
# build with the component present.
if(CONFIG_SOC_MIPI_DSI_SUPPORTED)
    idf_component_register(SRCS "esp_lcd_tc358762.c"
        INCLUDE_DIRS "include"
        PRIV_REQUIRES esp_driver_i2c esp_hw_support esp_hal_lcd
        REQUIRES esp_lcd)
else()
    idf_component_register(INCLUDE_DIRS "include")
endif()
