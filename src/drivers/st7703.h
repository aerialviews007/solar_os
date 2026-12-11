#pragma once

#include "solar_os_display_surface.h"
#include "esp_err.h"
#include "u8g2.h"

typedef struct solar_os_st7703 solar_os_st7703_t;
typedef struct {
    int reset, backlight;
    uint8_t rotation, ldo_channel;
    bool backlight_active_high;
} solar_os_st7703_config_t;

esp_err_t solar_os_st7703_create(const solar_os_st7703_config_t *, solar_os_st7703_t **);
esp_err_t solar_os_st7703_destroy(solar_os_st7703_t *);
u8g2_t *solar_os_st7703_u8g2(solar_os_st7703_t *);
esp_err_t solar_os_st7703_resume(solar_os_st7703_t *);
esp_err_t solar_os_st7703_shutdown(solar_os_st7703_t *);
esp_err_t solar_os_st7703_power_save(solar_os_st7703_t *, bool);
esp_err_t solar_os_st7703_frame(void *, const solar_os_display_raster_t *);
esp_err_t solar_os_st7703_surface(void *, const solar_os_display_surface_t *);
esp_err_t solar_os_st7703_colors(solar_os_st7703_t *, uint32_t foreground, uint32_t background);
bool solar_os_st7703_has_backlight(const solar_os_st7703_t *);
esp_err_t solar_os_st7703_get_brightness(const solar_os_st7703_t *, uint8_t *);
esp_err_t solar_os_st7703_set_brightness(solar_os_st7703_t *, uint8_t);
