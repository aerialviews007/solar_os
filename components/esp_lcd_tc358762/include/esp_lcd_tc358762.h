/* TC358762 DSI-to-DPI bridge panel driver (Raspberry Pi 7" 800x480 and clones).
 *
 * The Raspberry Pi 7" touchscreen is not a native DSI panel: it is a DPI LCD
 * behind a Toshiba TC358762 DSI-DPI bridge, with an ATTINY-compatible
 * microcontroller on the I2C bus doing power sequencing, resets and the
 * backlight PWM. The bridge itself is programmed through MIPI DSI generic
 * long writes; the ATTINY also has an I2C register window onto the bridge.
 *
 * Register maps and power/init sequences follow the Raspberry Pi firmware
 * facts documented by the Linux panel-raspberrypi-touchscreen driver; the
 * implementation here is original (see the NOTICE block in the .c file).
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_types.h"
#include "esp_lcd_mipi_dsi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_LCD_TC358762_ATTINY_DEFAULT_ADDRESS 0x45U

typedef struct {
    struct {
        esp_lcd_dsi_bus_handle_t dsi_bus;
        const esp_lcd_dpi_panel_config_t *dpi_config;
    } mipi_config;                      /*!< DSI bus and DPI video configuration */
    i2c_master_bus_handle_t i2c_bus;    /*!< I2C bus reaching the ATTINY (required) */
    uint8_t i2c_address;                /*!< ATTINY address; 0 selects 0x45 */
    uint8_t scl_speed_hz_khz;           /*!< ATTINY I2C speed; 0 selects 100 kHz */
} tc358762_vendor_config_t;

/**
 * @brief Create a panel backed by the TC358762 bridge.
 *
 * The returned handle wraps a standard MIPI DPI panel: esp_lcd_panel_reset()
 * powers the display down through the ATTINY, esp_lcd_panel_init() runs the
 * power-on sequence, programs the bridge over the DSI link and then starts
 * the DPI video stream.
 */
esp_err_t esp_lcd_new_panel_tc358762(esp_lcd_panel_io_handle_t io,
                                     const esp_lcd_panel_dev_config_t *panel_dev_config,
                                     esp_lcd_panel_handle_t *ret_panel);

/** Backlight duty for the ATTINY PWM register, 0..255. */
esp_err_t esp_lcd_panel_tc358762_set_brightness(esp_lcd_panel_handle_t panel, uint8_t duty);

#ifdef __cplusplus
}
#endif
