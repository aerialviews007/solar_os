#include "ft5406.h"

#include <string.h>
#include "esp_check.h"
#include "solar_os_buses.h"

/* FT5x06 family protocol (the FT5406 on the Raspberry Pi 7" display is the
 * generic variant): device mode at 0x00, gesture id at 0x01, contact count
 * at 0x02, then fixed 6-byte contact records from 0x03:
 *   [0] x high with event flags in bits 7..6, [1] x low,
 *   [2] y high with contact id in bits 7..4, [3] y low, [4] size, [5] spare.
 * Coordinates are the low 12 bits of the big-endian pairs; a record is live
 * unless its event flag is Reserved (0). */
#define FT5406_REG_MODE 0x00U
#define FT5406_REG_POINTS 0x03U
#define FT5406_MODE_OPERATING 0x00U

static const char *TAG = "ft5406";
static bool ready;
static char bus_name[SOLAR_OS_BUS_NAME_MAX];
static uint8_t device_address;

esp_err_t ft5406_init(const char *i2c_bus, uint8_t address)
{
    if (!i2c_bus || !i2c_bus[0] || address != FT5406_ADDRESS) return ESP_ERR_INVALID_ARG;
    if (ready) return strcmp(bus_name, i2c_bus) == 0 && device_address == address
        ? ESP_OK : ESP_ERR_INVALID_STATE;
    /* Confirm the controller answers and reports operating mode. */
    uint8_t header[3] = {0};
    const uint8_t reg = FT5406_REG_MODE;
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_transmit_receive(i2c_bus, address,
        &reg, 1, header, sizeof(header)), TAG, "ft5406 not answering");
    if (header[0] != FT5406_MODE_OPERATING)
        ESP_LOGW(TAG, "controller reports mode 0x%02x", header[0]);
    strlcpy(bus_name, i2c_bus, sizeof(bus_name));
    device_address = address;
    ready = true;
    return ESP_OK;
}

esp_err_t ft5406_read(ft5406_sample_t *sample)
{
    if (!sample) return ESP_ERR_INVALID_ARG;
    if (!ready) return ESP_ERR_INVALID_STATE;
    memset(sample, 0, sizeof(*sample));
    uint8_t header[3] = {0};
    const uint8_t reg = FT5406_REG_MODE;
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_transmit_receive(bus_name, device_address,
        &reg, 1, header, sizeof(header)), TAG, "status read failed");
    sample->valid = true;
    const uint8_t count = header[2] & 0x0fU;
    if (!count) return ESP_OK;
    uint8_t point[6] = {0};
    const uint8_t point_reg = FT5406_REG_POINTS;
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_transmit_receive(bus_name, device_address,
        &point_reg, 1, point, sizeof(point)), TAG, "point read failed");
    const unsigned event = (point[0] >> 6) & 0x03U;
    if (!event) return ESP_OK; /* Reserved record: no live contact */
    sample->touched = true;
    sample->x = (uint16_t)((((uint16_t)point[0] << 8) | point[1]) & 0x0fffU);
    sample->y = (uint16_t)((((uint16_t)point[2] << 8) | point[3]) & 0x0fffU);
    sample->id = (uint8_t)((point[2] >> 4) & 0x0fU);
    return ESP_OK;
}

void ft5406_deinit(void)
{
    ready = false;
    bus_name[0] = '\0';
    device_address = 0;
}
