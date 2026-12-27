idf_component_register(SRCS "esp_lcd_tc358762.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_i2c esp_hw_support esp_hal_lcd
    REQUIRES esp_lcd)
