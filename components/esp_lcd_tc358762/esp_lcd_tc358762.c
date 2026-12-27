/* TC358762 DSI-to-DPI bridge panel driver (Raspberry Pi 7" 800x480 class).
 *
 * NOTICE: The ATTINY register map, the TC358762 register addresses, the
 * power sequence and the bridge init values reproduced below are the
 * documented Raspberry Pi firmware facts carried by the Linux drivers
 * (drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c and the
 * rpi-panel-attiny regulator/backlight drivers). They describe the hardware
 * interface; the code here is an original ESP-IDF implementation in the
 * esp_lcd vendor-panel style, MIT licensed like the rest of this tree.
 *
 * The panel is three parts on one flex: the DPI LCD, a TC358762 bridge whose
 * registers are reached with MIPI DSI generic long writes, and an ATTINY MCU
 * on I2C (default 0x45) that owns power rails, resets and the backlight PWM.
 * Nothing works until the ATTINY has powered the bridge and released its
 * reset line, which is why the power sequence runs before any DSI traffic.
 */

/* MIPI-DSI (esp_lcd_mipi_dsi.h) exists only on DSI-capable SoCs. Keep the
 * component registration unconditional - PlatformIO's SCons side parses the
 * CMakeLists naively and mis-arms conditional registrations - and compile
 * this translation unit out instead. */
#if CONFIG_SOC_MIPI_DSI_SUPPORTED

#include <stdlib.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_interface.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_tc358762.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/mipi_dsi_hal.h"
#include "hal/mipi_dsi_types.h"

static const char *TAG = "tc358762";

/* ATTINY power-controller registers (one-byte address, one-byte value). */
#define ATTINY_REG_ID 0x80U       /* firmware revision: 0xde (v1) or 0xc3 (v2) */
#define ATTINY_REG_PORTA 0x81U
#define ATTINY_REG_PORTB 0x82U
#define ATTINY_REG_PORTC 0x83U
#define ATTINY_REG_PWM 0x86U      /* backlight duty, 0..255 */
#define ATTINY_REG_ADDR_H 0x8DU   /* back-channel window onto bridge registers */
#define ATTINY_REG_ADDR_L 0x8CU
#define ATTINY_REG_DATA_H 0x90U
#define ATTINY_REG_DATA_L 0x91U

#define ATTINY_PORTA_LCD_LR (1U << 2)     /* orientation used by the stock firmware */
#define ATTINY_PORTB_VCC_N (1U << 1)
#define ATTINY_PORTB_MAIN (1U << 7)       /* panel main regulator */
#define ATTINY_PORTC_LED_EN (1U << 0)
#define ATTINY_PORTC_RST_TP_N (1U << 1)   /* touch reset, active low */
#define ATTINY_PORTC_RST_LCD_N (1U << 2)  /* LCD reset, active low */
#define ATTINY_PORTC_RST_BRIDGE_N (1U << 3) /* bridge reset, active low */

/* TC358762 registers touched by the stock init. The bridge's own boot
 * configuration already carries the 800x480 DPI timing, so the timing
 * registers are deliberately left alone (same as the Linux driver). */
#define BRIDGE_PPI_STARTPPI 0x0104U
#define BRIDGE_PPI_LPTXTIMECNT 0x0114U
#define BRIDGE_PPI_D0S_ATMR 0x0144U
#define BRIDGE_PPI_D1S_ATMR 0x0148U
#define BRIDGE_PPI_D0S_CLRSIPOCOUNT 0x0164U
#define BRIDGE_PPI_D1S_CLRSIPOCOUNT 0x0168U
#define BRIDGE_DSI_STARTDSI 0x0204U
#define BRIDGE_DSI_LANEENABLE 0x0210U
#define BRIDGE_SYSPMCTRL 0x047CU
#define BRIDGE_LCDCTRL 0x0420U
#define BRIDGE_SPICMR 0x0450U
#define BRIDGE_SYSCTRL 0x0464U

#define BRIDGE_LANE_CLOCK (1U << 0)
#define BRIDGE_LANE_D0 (1U << 1)

typedef struct {
    uint16_t reg;
    uint32_t value;
    uint16_t delay_ms;
} bridge_write_t;

/* Stock sequence: enable the clock+D0 lanes, set PPI counters, leave SPI
 * disabled, keep the RGB888/vtiming LCD control, arm the bridge PLL, then
 * start PPI and DSI with settles around each. */
static const bridge_write_t bridge_init[] = {
    {BRIDGE_DSI_LANEENABLE, BRIDGE_LANE_CLOCK | BRIDGE_LANE_D0, 0},
    {BRIDGE_PPI_D0S_CLRSIPOCOUNT, 0x05, 0},
    {BRIDGE_PPI_D1S_CLRSIPOCOUNT, 0x05, 0},
    {BRIDGE_PPI_D0S_ATMR, 0x00, 0},
    {BRIDGE_PPI_D1S_ATMR, 0x00, 0},
    {BRIDGE_PPI_LPTXTIMECNT, 0x03, 0},
    {BRIDGE_SPICMR, 0x00, 0},
    {BRIDGE_LCDCTRL, 0x00100150, 0},
    {BRIDGE_SYSCTRL, 0x040f, 100},
    {BRIDGE_PPI_STARTPPI, 0x01, 0},
    {BRIDGE_DSI_STARTDSI, 0x01, 100},
};

/* esp_lcd_new_dsi_bus() keeps its HAL context inside an opaque object whose
 * first members are unchanged across the IDF versions we target. Mirror just
 * those to reach the generic packet FIFO; rpi_hal_from_bus() validates the
 * result so an IDF layout change fails loudly instead of scribbling
 * registers. */
typedef struct {
    int bus_id;
    mipi_dsi_hal_context_t hal;
} dsi_bus_layout_t;

static esp_err_t rpi_hal_from_bus(esp_lcd_dsi_bus_handle_t bus, mipi_dsi_hal_context_t **out)
{
    mipi_dsi_hal_context_t *hal = &((dsi_bus_layout_t *)bus)->hal;
    ESP_RETURN_ON_FALSE(hal->host && hal->bridge &&
                        hal->lane_bit_rate_mbps >= 80.0f && hal->lane_bit_rate_mbps <= 1500.0f,
                        ESP_ERR_INVALID_STATE, TAG,
                        "unexpected esp_lcd_dsi_bus_t layout; this driver needs updating for this IDF");
    *out = hal;
    return ESP_OK;
}

typedef struct {
    esp_lcd_dsi_bus_handle_t dsi_bus;
    mipi_dsi_hal_context_t *hal;
    i2c_master_dev_handle_t attiny;
    uint8_t virtual_channel;
    uint8_t brightness;
    esp_err_t (*del)(esp_lcd_panel_t *panel);
    esp_err_t (*init)(esp_lcd_panel_t *panel);
} tc358762_context_t;

static esp_err_t attiny_write(tc358762_context_t *ctx, uint8_t reg, uint8_t value)
{
    const uint8_t tx[2] = {reg, value};
    return i2c_master_transmit(ctx->attiny, tx, sizeof(tx), 100);
}

static esp_err_t attiny_read(tc358762_context_t *ctx, uint8_t reg, uint8_t *value)
{
    /* The ATTINY firmware bit-bangs its I2C side and tolerates no repeated
     * start: the register address and the data go out as two transactions. */
    ESP_RETURN_ON_ERROR(i2c_master_transmit(ctx->attiny, &reg, 1, 100), TAG, "attiny address write failed");
    esp_rom_delay_us(200);
    return i2c_master_receive(ctx->attiny, value, 1, 100);
}

static void bridge_write(tc358762_context_t *ctx, uint16_t reg, uint32_t value)
{
    /* One generic long write (data type 0x29): 16-bit register address and
     * 32-bit value, both little endian. */
    const uint8_t msg[6] = {
        (uint8_t)reg, (uint8_t)(reg >> 8),
        (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24),
    };
    mipi_dsi_hal_host_gen_write_long_packet(ctx->hal, ctx->virtual_channel,
        MIPI_DSI_DT_GENERIC_LONG_WRITE, msg, sizeof(msg));
}

/* Power rails per the maintained Linux sequence: hold everything in reset,
 * set panel orientation, raise the main rail, enable the LED rail, then
 * release the bridge/LCD/touch resets. The trailing window write pokes 0
 * into bridge register 0x047c, which the ATTINY firmware performs on the way
 * out of reset (v2 firmware has no REG_POWERON shortcut at all). */
static esp_err_t power_on(tc358762_context_t *ctx)
{
    esp_rom_delay_us(1);
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_PORTC, 0), TAG, "reset assertion failed");
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_PORTA, ATTINY_PORTA_LCD_LR), TAG, "porta write failed");
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_PORTB, ATTINY_PORTB_MAIN), TAG, "main rail failed");
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_PORTC, ATTINY_PORTC_LED_EN), TAG, "led rail failed");
    vTaskDelay(pdMS_TO_TICKS(80));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_PORTC, ATTINY_PORTC_LED_EN |
        ATTINY_PORTC_RST_BRIDGE_N | ATTINY_PORTC_RST_LCD_N | ATTINY_PORTC_RST_TP_N),
        TAG, "reset release failed");
    vTaskDelay(pdMS_TO_TICKS(8));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_ADDR_H, (uint8_t)(BRIDGE_SYSPMCTRL >> 8)), TAG, "bridge window addr failed");
    vTaskDelay(pdMS_TO_TICKS(8));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_ADDR_L, (uint8_t)BRIDGE_SYSPMCTRL), TAG, "bridge window addr failed");
    vTaskDelay(pdMS_TO_TICKS(8));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_DATA_H, 0), TAG, "bridge window data failed");
    vTaskDelay(pdMS_TO_TICKS(8));
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_DATA_L, 0), TAG, "bridge window data failed");
    vTaskDelay(pdMS_TO_TICKS(100));
    return ESP_OK;
}

static void power_off(tc358762_context_t *ctx)
{
    (void)attiny_write(ctx, ATTINY_REG_PWM, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    (void)attiny_write(ctx, ATTINY_REG_PORTA, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    (void)attiny_write(ctx, ATTINY_REG_PORTB, ATTINY_PORTB_VCC_N);
    vTaskDelay(pdMS_TO_TICKS(10));
    (void)attiny_write(ctx, ATTINY_REG_PORTC, 0);
    vTaskDelay(pdMS_TO_TICKS(30));
}

static esp_err_t panel_reset(esp_lcd_panel_t *panel)
{
    power_off(((tc358762_context_t *)panel->user_data));
    return ESP_OK;
}

static esp_err_t panel_init(esp_lcd_panel_t *panel)
{
    tc358762_context_t *ctx = panel->user_data;
    uint8_t id = 0;
    ESP_RETURN_ON_ERROR(attiny_read(ctx, ATTINY_REG_ID, &id), TAG,
        "no ATTINY on the DSI flex (is the display powered and seated?)");
    if (id != 0xde && id != 0xc3)
        ESP_LOGW(TAG, "unknown ATTINY firmware id 0x%02x, continuing with the standard sequence", id);
    else
        ESP_LOGI(TAG, "ATTINY id 0x%02x (%s)", id, id == 0xde ? "revision 1" : "revision 2");
    ESP_RETURN_ON_ERROR(power_on(ctx), TAG, "display power-on failed");
    for (size_t i = 0; i < sizeof(bridge_init) / sizeof(bridge_init[0]); ++i) {
        bridge_write(ctx, bridge_init[i].reg, bridge_init[i].value);
        if (bridge_init[i].delay_ms) vTaskDelay(pdMS_TO_TICKS(bridge_init[i].delay_ms));
    }
    ESP_RETURN_ON_ERROR(ctx->init(panel), TAG, "DPI video stream failed to start");
    ESP_RETURN_ON_ERROR(attiny_write(ctx, ATTINY_REG_PWM, ctx->brightness), TAG, "backlight failed");
    return ESP_OK;
}

static esp_err_t panel_disp_on_off(esp_lcd_panel_t *panel, bool on_off)
{
    tc358762_context_t *ctx = panel->user_data;
    return attiny_write(ctx, ATTINY_REG_PWM, on_off ? ctx->brightness : 0);
}

static esp_err_t panel_del(esp_lcd_panel_t *panel)
{
    tc358762_context_t *ctx = panel->user_data;
    power_off(ctx);
    const esp_err_t error = ctx->del(panel);
    if (error) return error; /* leave the context attached so delete can be retried */
    i2c_master_bus_rm_device(ctx->attiny);
    free(ctx);
    return ESP_OK;
}

esp_err_t esp_lcd_panel_tc358762_set_brightness(esp_lcd_panel_handle_t panel, uint8_t duty)
{
    ESP_RETURN_ON_FALSE(panel, ESP_ERR_INVALID_ARG, TAG, "null panel");
    tc358762_context_t *ctx = panel->user_data;
    ctx->brightness = duty;
    return attiny_write(ctx, ATTINY_REG_PWM, duty);
}

esp_err_t esp_lcd_new_panel_tc358762(esp_lcd_panel_io_handle_t io,
                                     const esp_lcd_panel_dev_config_t *panel_dev_config,
                                     esp_lcd_panel_handle_t *ret_panel)
{
    ESP_RETURN_ON_FALSE(io && panel_dev_config && ret_panel, ESP_ERR_INVALID_ARG, TAG, "invalid arguments");
    const tc358762_vendor_config_t *vendor = (const tc358762_vendor_config_t *)panel_dev_config->vendor_config;
    ESP_RETURN_ON_FALSE(vendor && vendor->mipi_config.dsi_bus && vendor->mipi_config.dpi_config &&
                        vendor->i2c_bus, ESP_ERR_INVALID_ARG, TAG,
                        "vendor config needs the dsi bus, the dpi config and an i2c bus");

    tc358762_context_t *ctx = calloc(1, sizeof(*ctx));
    ESP_RETURN_ON_FALSE(ctx, ESP_ERR_NO_MEM, TAG, "no memory for bridge context");

    const i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = vendor->i2c_address ? vendor->i2c_address : ESP_LCD_TC358762_ATTINY_DEFAULT_ADDRESS,
        .scl_speed_hz = (vendor->scl_speed_hz_khz ? vendor->scl_speed_hz_khz : 100) * 1000,
    };
    esp_err_t error = i2c_master_bus_add_device(vendor->i2c_bus, &device, &ctx->attiny);
    if (error) { free(ctx); return error; }

    if (rpi_hal_from_bus(vendor->mipi_config.dsi_bus, &ctx->hal) != ESP_OK) {
        i2c_master_bus_rm_device(ctx->attiny);
        free(ctx);
        return ESP_ERR_INVALID_STATE;
    }
    ctx->dsi_bus = vendor->mipi_config.dsi_bus;
    ctx->virtual_channel = vendor->mipi_config.dpi_config->virtual_channel;
    ctx->brightness = 255;

    error = esp_lcd_new_panel_dpi(vendor->mipi_config.dsi_bus, vendor->mipi_config.dpi_config, ret_panel);
    if (error) {
        i2c_master_bus_rm_device(ctx->attiny);
        free(ctx);
        return error;
    }

    esp_lcd_panel_t *panel = *ret_panel;
    ctx->del = panel->del;
    ctx->init = panel->init;
    panel->del = panel_del;
    panel->init = panel_init;
    panel->reset = panel_reset;
    panel->disp_on_off = panel_disp_on_off;
    panel->user_data = ctx;
    ESP_LOGI(TAG, "TC358762 bridge panel ready (ATTINY 0x%02x)", device.device_address);
    return ESP_OK;
}

#endif  /* CONFIG_SOC_MIPI_DSI_SUPPORTED */
