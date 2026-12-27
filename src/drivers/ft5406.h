#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define FT5406_ADDRESS 0x38U

typedef struct {
    bool valid;    /* the controller answered */
    bool touched;  /* at least one live contact */
    uint16_t x;
    uint16_t y;
    uint8_t id;
} ft5406_sample_t;

/* The FT5406 on the Raspberry Pi 7" display needs no reset or init line of
 * its own: the display's ATTINY releases its reset during panel power-on,
 * and the controller is read by polling (the FPC carries no interrupt line
 * to the host on this carrier). */
esp_err_t ft5406_init(const char *i2c_bus, uint8_t address);
esp_err_t ft5406_read(ft5406_sample_t *sample);
void ft5406_deinit(void);
