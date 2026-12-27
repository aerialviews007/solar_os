#pragma once

#include "solar_os_bus_types.h"
#include "solar_os_display_surface.h"
#include "esp_err.h"
#include "u8g2.h"

#define TC358762_ATTINY_ADDRESS 0x45U

typedef struct solar_os_tc358762 solar_os_tc358762_t;
typedef struct {
    char i2c_bus[SOLAR_OS_BUS_NAME_MAX]; /* bus reaching the display's ATTINY */
    uint8_t i2c_address;                 /* ATTINY address (TC358762_ATTINY_ADDRESS default) */
    uint8_t rotation, ldo_channel;
} solar_os_tc358762_config_t;

esp_err_t solar_os_tc358762_create(const solar_os_tc358762_config_t *, solar_os_tc358762_t **);
esp_err_t solar_os_tc358762_destroy(solar_os_tc358762_t *);
u8g2_t *solar_os_tc358762_u8g2(solar_os_tc358762_t *);
esp_err_t solar_os_tc358762_resume(solar_os_tc358762_t *);
esp_err_t solar_os_tc358762_shutdown(solar_os_tc358762_t *);
esp_err_t solar_os_tc358762_power_save(solar_os_tc358762_t *, bool);
esp_err_t solar_os_tc358762_frame(void *, const solar_os_display_raster_t *);
esp_err_t solar_os_tc358762_surface(void *, const solar_os_display_surface_t *);
esp_err_t solar_os_tc358762_colors(solar_os_tc358762_t *, uint32_t foreground, uint32_t background);
bool solar_os_tc358762_has_backlight(const solar_os_tc358762_t *);
esp_err_t solar_os_tc358762_get_brightness(const solar_os_tc358762_t *, uint8_t *);
esp_err_t solar_os_tc358762_set_brightness(solar_os_tc358762_t *, uint8_t);
