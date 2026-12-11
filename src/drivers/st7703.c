#include "st7703.h"

#include <stddef.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st7703.h"
#include "esp_ldo_regulator.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "solar_os_memory.h"
#include "solar_os_rgb_panel_buffer.h"

#define WIDTH 720U
#define HEIGHT 720U
#define ROW_ALIGNMENT 4U
#define TILE_COLUMNS ((WIDTH + 7U) / 8U)
#define TILE_ROWS ((HEIGHT + 7U) / 8U)
#define DSI_LANE_BIT_RATE_MBPS 600U
#define DPI_CLOCK_MHZ 46U

/* YDP400BT001-V4 / YDP400B001-V1 (OSPTek 4.0" 720x720, ST7703I). Sequence is the
 * vendor panel-fixture list ("ST7703_BOE3.95_testOK.c") from
 * https://github.com/osptek/display-tft-4inch-720x720 (examples/
 * esp32p4-st7703-mipi-display-test/main/AppInit/lcd_init.cc, CC BY 4.0),
 * re-expressed for espressif/esp_lcd_st7703's st7703_lcd_init_cmd_t.
 * 0xBA SETMIPI encodes 2 data lanes; 0x3A=0x77 is 24-bit colour on the wire. */
static const st7703_lcd_init_cmd_t vendor_init[] = {
    {0x11, NULL, 0, 1000},
    {0xB9, (uint8_t []){0xF1, 0x12, 0x83}, 3, 0},
    {0xB1, (uint8_t []){0x00, 0x00, 0x00, 0xDA, 0x80}, 5, 0},
    {0xB2, (uint8_t []){0x3C, 0x12, 0x30}, 3, 0},
    {0xB3, (uint8_t []){0x10, 0x10, 0x28, 0x28, 0x03, 0xFF, 0x00, 0x00, 0x00, 0x00}, 10, 0},
    {0xB4, (uint8_t []){0x80}, 1, 0},
    {0xB5, (uint8_t []){0x0A, 0x0A}, 2, 0},
    {0xB6, (uint8_t []){0x97, 0x97}, 2, 0},
    {0xB8, (uint8_t []){0x26, 0x22, 0xF0, 0x63}, 4, 0},
    {0xBA, (uint8_t []){0x31, 0x81, 0x05, 0xF9, 0x0E, 0x0E, 0x20, 0x00, 0x00, 0x00,
                       0x00, 0x00, 0x00, 0x00, 0x44, 0x25, 0x00, 0x90, 0x0A, 0x00,
                       0x00, 0x01, 0x4F, 0x01, 0x00, 0x00, 0x37}, 27, 0},
    {0xBC, (uint8_t []){0x47}, 1, 0},
    {0xBF, (uint8_t []){0x02, 0x11, 0x00}, 3, 0},
    {0xC0, (uint8_t []){0x73, 0x73, 0x50, 0x50, 0x00, 0x00, 0x12, 0x70, 0x00}, 9, 0},
    {0xC1, (uint8_t []){0x43, 0x00, 0x32, 0x32, 0x77, 0xC1, 0xFF, 0xFF, 0xCC, 0xCC,
                       0x77, 0x77}, 12, 0},
    {0xC6, (uint8_t []){0x82, 0x00, 0xBF, 0xFF, 0x00, 0xFF}, 6, 0},
    {0xC7, (uint8_t []){0xB8, 0x00, 0x0A, 0x00, 0x00, 0x00}, 6, 0},
    {0xC8, (uint8_t []){0x10, 0x40, 0x1E, 0x02}, 4, 0},
    {0xCC, (uint8_t []){0x0B}, 1, 0},
    {0xE0, (uint8_t []){0x00, 0x0B, 0x10, 0x2C, 0x3D, 0x3F, 0x42, 0x3A, 0x07, 0x0D,
                       0x0F, 0x13, 0x15, 0x13, 0x14, 0x0F, 0x16, 0x00, 0x0B, 0x10,
                       0x2C, 0x3D, 0x3F, 0x42, 0x3A, 0x07, 0x0D, 0x0F, 0x13, 0x15,
                       0x13, 0x14, 0x0F, 0x16}, 34, 0},
    {0xE3, (uint8_t []){0x03, 0x03, 0x03, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00,
                       0xFF, 0x00, 0xC0, 0x10}, 14, 0},
    {0xE9, (uint8_t []){0xC8, 0x10, 0x0A, 0x00, 0x00, 0x80, 0x81, 0x12, 0x31, 0x23,
                       0x4F, 0x86, 0xA0, 0x00, 0x47, 0x08, 0x00, 0x00, 0x0C, 0x00,
                       0x00, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x98, 0x02,
                       0x8B, 0xAF, 0x46, 0x02, 0x88, 0x88, 0x88, 0x88, 0x88, 0x98,
                       0x13, 0x8B, 0xAF, 0x57, 0x13, 0x88, 0x88, 0x88, 0x88, 0x88,
                       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                       0x00, 0x00, 0x00}, 63, 0},
    {0xEA, (uint8_t []){0x97, 0x0C, 0x09, 0x09, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00,
                       0x00, 0x00, 0x9F, 0x31, 0x8B, 0xA8, 0x31, 0x75, 0x88, 0x88,
                       0x88, 0x88, 0x88, 0x9F, 0x20, 0x8B, 0xA8, 0x20, 0x64, 0x88,
                       0x88, 0x88, 0x88, 0x88, 0x23, 0x00, 0x00, 0x02, 0xB0, 0x00,
                       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                       0x00, 0x00, 0x00, 0x00, 0x40, 0x80, 0x81, 0x00, 0x00, 0x00,
                       0x00}, 61, 0},
    {0xEF, (uint8_t []){0xFF, 0xFF, 0x01}, 3, 0},
    {0x3A, (uint8_t []){0x77}, 1, 0},
    {0x29, NULL, 0, 150},
};

struct solar_os_st7703 {
    solar_os_st7703_config_t config;
    solar_os_rgb_panel_buffer_t image;
    u8g2_t u8g2;
    u8x8_display_info_t info;
    uint8_t *mono;
    uint8_t dirty_rows[(HEIGHT + 7U) / 8U];
    uint32_t mono_hashes[(HEIGHT + 7U) / 8U];
    uint64_t mono_valid_rows;
    const uint8_t *surface_data;
    uint32_t surface_palette_hash;
    uint16_t surface_stride;
    solar_os_display_rotation_t surface_rotation;
    uint32_t frame_hashes[(HEIGHT + 7U) / 8U];
    uint64_t frame_valid_rows;
    uint32_t frame_palette_hash;
    uint16_t frame_width, frame_height;
    solar_os_display_rotation_t frame_rotation;
    bool frame_cached, frame_inverted;
    esp_ldo_channel_handle_t ldo;
    esp_lcd_dsi_bus_handle_t bus;
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t panel;
    SemaphoreHandle_t mutex;
    StaticSemaphore_t mutex_storage;
    uint16_t foreground, background;
    uint8_t brightness;
    bool ready, sleeping;
    esp_err_t last_error;
};

static esp_err_t backlight(solar_os_st7703_t *d, bool enabled)
{
    if (d->config.backlight < 0) return ESP_OK;
    const uint8_t percent = enabled ? d->brightness : 0;
    /* The carrier's SY7200 boost carries a bare EN line: dimming by PWM is not
     * wired, so any non-zero brightness switches the string fully on. */
    return gpio_set_level(d->config.backlight,
        (percent ? 1U : 0U) == (d->config.backlight_active_high ? 1U : 0U));
}

static esp_err_t flush_rows(solar_os_st7703_t *d, uint16_t first, uint16_t end)
{
    /* The DPI panel keeps one PSRAM frame buffer that the scan reads
     * continuously; draw_bitmap copies full-width bands into it (compact
     * source, matching the driver's assumption) and write-backs the cache. */
    return esp_lcd_panel_draw_bitmap(d->panel, 0, first, WIDTH, end,
        d->image.pixels + (size_t)first * WIDTH * 2U);
}

static bool rows_dirty(const solar_os_st7703_t *d, uint16_t y)
{
    return (d->dirty_rows[y / 8U] & (0x0fU << (y & 7U))) != 0;
}

static esp_err_t flush_changed_rows(solar_os_st7703_t *d)
{
    for (uint16_t y = 0; y < HEIGHT;) {
        if (!rows_dirty(d, y)) { y += ROW_ALIGNMENT; continue; }
        const uint16_t first = y;
        do { y += ROW_ALIGNMENT; } while (y < HEIGHT && rows_dirty(d, y));
        const esp_err_t error = flush_rows(d, first, y);
        if (error) return error; /* Retain dirty rows so the next presentation retries. */
        for (uint16_t row = first; row < y; row += ROW_ALIGNMENT)
            d->dirty_rows[row / 8U] &= ~(0x0fU << (row & 7U));
    }
    return ESP_OK;
}

static solar_os_st7703_t *from_u8x8(u8x8_t *u)
{
    return (solar_os_st7703_t *)((uint8_t *)u - offsetof(solar_os_st7703_t, u8g2) - offsetof(u8g2_t, u8x8));
}

static uint32_t hash_bytes(const uint8_t *data, size_t size)
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < size; i++) hash = (hash ^ data[i]) * UINT32_C(16777619);
    return hash;
}

static uint8_t display_callback(u8x8_t *u, uint8_t message, uint8_t count, void *arg)
{
    solar_os_st7703_t *d = from_u8x8(u);
    if (message == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
        u8x8_d_helper_display_setup_memory(u, &d->info); return 1;
    }
    if (message == U8X8_MSG_DISPLAY_INIT) return d->ready;
    if (message == U8X8_MSG_DISPLAY_SET_POWER_SAVE) {
        d->last_error = solar_os_st7703_power_save(d, count != 0);
        return d->last_error == ESP_OK;
    }
    if (message == U8X8_MSG_DISPLAY_REFRESH && d->ready) {
        xSemaphoreTake(d->mutex, portMAX_DELAY);
        d->last_error = flush_changed_rows(d);
        xSemaphoreGive(d->mutex);
        return d->last_error == ESP_OK;
    }
    if (message != U8X8_MSG_DISPLAY_DRAW_TILE || !arg || !d->ready) return 0;
    const u8x8_tile_t *tile = arg;
    if (!tile->tile_ptr || !tile->cnt || tile->x_pos * 8U >= WIDTH || tile->y_pos * 8U >= HEIGHT)
        return 0;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    uint16_t y0 = (uint16_t)tile->y_pos * 8U;
    uint16_t x0 = (uint16_t)tile->x_pos * 8U;
    uint16_t y1 = y0 + 8U < HEIGHT ? y0 + 8U : HEIGHT;
    uint16_t x1 = x0 + (uint16_t)tile->cnt * 8U;
    if (x1 > WIDTH) x1 = WIDTH;
    const uint64_t row_bit = UINT64_C(1) << tile->y_pos;
    const bool full_row = x0 == 0 && x1 == WIDTH;
    const uint32_t hash = full_row ? hash_bytes(tile->tile_ptr, WIDTH) : 0;
    if (full_row && (d->mono_valid_rows & row_bit) && d->mono_hashes[tile->y_pos] == hash) {
        xSemaphoreGive(d->mutex);
        return 1;
    }
    d->surface_data = NULL;
    d->frame_cached = false;
    for (uint16_t y = y0; y < y1; ++y) {
        for (uint16_t x = x0; x < x1; ++x) {
            uint16_t color = tile->tile_ptr[x - x0] & (1U << (y - y0)) ? d->background : d->foreground;
            solar_os_rgb_panel_put(&d->image, x, y, color);
        }
    }
    if (full_row) {
        d->mono_hashes[tile->y_pos] = hash;
        d->mono_valid_rows |= row_bit;
    } else d->mono_valid_rows &= ~row_bit;
    d->last_error = ESP_OK;
    xSemaphoreGive(d->mutex);
    return d->last_error == ESP_OK;
}

esp_err_t solar_os_st7703_resume(solar_os_st7703_t *d)
{
    if (!d || !d->panel) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    d->ready = false;
    d->mono_valid_rows = 0;
    d->surface_data = NULL;
    d->frame_cached = false;
    esp_err_t error = backlight(d, false);
    /* The component toggles the RST line (5/10/120 ms) and re-sends the vendor
     * init sequence in DSI command mode before video resumes. */
    if (!error) error = esp_lcd_panel_reset(d->panel);
    if (!error) error = esp_lcd_panel_init(d->panel);
    if (!error) error = flush_rows(d, 0, HEIGHT);
    if (!error) memset(d->dirty_rows, 0, sizeof(d->dirty_rows));
    if (!error) error = esp_lcd_panel_disp_on_off(d->panel, true);
    if (!error) error = backlight(d, true);
    d->ready = error == ESP_OK;
    d->sleeping = false;
    d->last_error = error;
    xSemaphoreGive(d->mutex);
    return error;
}

esp_err_t solar_os_st7703_power_save(solar_os_st7703_t *d, bool enabled)
{
    if (!d || !d->ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    esp_err_t error = enabled ? backlight(d, false) : ESP_OK;
    if (!error) error = esp_lcd_panel_disp_on_off(d->panel, !enabled);
    if (!error && !enabled) error = backlight(d, true);
    if (!error) d->sleeping = enabled;
    xSemaphoreGive(d->mutex);
    return error;
}

esp_err_t solar_os_st7703_shutdown(solar_os_st7703_t *d)
{
    if (!d) return ESP_OK;
    esp_err_t error = solar_os_st7703_power_save(d, true);
    if (error) return error;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    /* The boost EN line must not float: an unpowered backlight with the panel
     * still scanning wastes a few tens of mA and confuses shutdown tests. */
    error = backlight(d, false);
    d->ready = false;
    xSemaphoreGive(d->mutex);
    return error;
}

esp_err_t solar_os_st7703_destroy(solar_os_st7703_t *d)
{
    if (!d) return ESP_OK;
    (void)backlight(d, false);
    if (d->panel) {
        esp_err_t error = esp_lcd_panel_del(d->panel); /* also deletes the DPI panel */
        if (error) return error;
        d->panel = NULL;
    }
    if (d->io) {
        esp_err_t error = esp_lcd_panel_io_del(d->io);
        if (error) return error;
        d->io = NULL;
    }
    if (d->bus) {
        esp_err_t error = esp_lcd_del_dsi_bus(d->bus);
        if (error) return error;
        d->bus = NULL;
    }
    if (d->ldo) { (void)esp_ldo_release_channel(d->ldo); d->ldo = NULL; }
    if (d->config.backlight >= 0) (void)gpio_reset_pin(d->config.backlight);
    if (d->config.reset >= 0) (void)gpio_reset_pin(d->config.reset);
    solar_os_memory_free(d->mono);
    solar_os_memory_free(d->image.pixels);
    if (d->mutex) vSemaphoreDelete(d->mutex);
    solar_os_memory_free(d);
    return ESP_OK;
}

esp_err_t solar_os_st7703_create(const solar_os_st7703_config_t *c, solar_os_st7703_t **out)
{
    if (!c || !out || c->rotation > 3 || c->ldo_channel < 1 || c->ldo_channel > 3)
        return ESP_ERR_INVALID_ARG;
    if (!GPIO_IS_VALID_GPIO(c->reset) || (c->backlight >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(c->backlight)) ||
        (c->backlight >= 0 && c->backlight == c->reset)) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    solar_os_st7703_t *d = solar_os_memory_calloc(1, sizeof(*d), SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "st7703.state");
    if (!d) return ESP_ERR_NO_MEM;
    d->config = *c;
    d->background = 0xffff; d->brightness = 100;
    d->mutex = xSemaphoreCreateMutexStatic(&d->mutex_storage);
    d->image = (solar_os_rgb_panel_buffer_t){.width = WIDTH, .height = HEIGHT,
        .dirty_rows = d->dirty_rows};
    d->image.pixels = solar_os_memory_alloc(WIDTH * HEIGHT * 2U,
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "st7703.frame");
    d->mono = solar_os_memory_calloc(TILE_COLUMNS * TILE_ROWS, 8U,
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "st7703.text");
    esp_err_t error = d->image.pixels && d->mono && d->mutex ? ESP_OK : ESP_ERR_NO_MEM;
    if (!error && c->backlight >= 0) {
        gpio_config_t gpio = {.pin_bit_mask = 1ULL << c->backlight, .mode = GPIO_MODE_OUTPUT};
        error = gpio_set_level(c->backlight, !c->backlight_active_high);
        if (!error) error = gpio_config(&gpio);
    }
    /* The MIPI-DSI PHY needs 2.5 V from an on-chip LDO channel (chan 3 on the
     * OSPTek module; vendor examples refuse to power up without it). */
    if (!error) {
        const esp_ldo_channel_config_t ldo_config = {
            .chan_id = c->ldo_channel, .voltage_mv = 2500,
        };
        error = esp_ldo_acquire_channel(&ldo_config, &d->ldo);
    }
    if (!error) {
        const esp_lcd_dsi_bus_config_t bus = {
            .bus_id = 0, .num_data_lanes = 2, .lane_bit_rate_mbps = DSI_LANE_BIT_RATE_MBPS,
        };
        error = esp_lcd_new_dsi_bus(&bus, &d->bus);
    }
    if (!error) {
        const esp_lcd_dbi_io_config_t dbi = {
            .virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8,
        };
        error = esp_lcd_new_panel_io_dbi(d->bus, &dbi, &d->io);
    }
    if (!error) {
        /* One frame buffer: partial draw_bitmap flushes update the buffer the
         * scan reads; a second FB would show stale rows on every flip. */
        static const esp_lcd_dpi_panel_config_t dpi = {
            .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
            .dpi_clock_freq_mhz = DPI_CLOCK_MHZ,
            .virtual_channel = 0,
            .in_color_format = LCD_COLOR_FMT_RGB565,
            .out_color_format = LCD_COLOR_FMT_RGB565,
            .num_fbs = 1,
            .video_timing = {
                .h_size = WIDTH, .v_size = HEIGHT,
                .hsync_back_porch = 120, .hsync_pulse_width = 60, .hsync_front_porch = 106,
                .vsync_back_porch = 20, .vsync_pulse_width = 4, .vsync_front_porch = 20,
            },
        };
        const st7703_vendor_config_t vendor = {
            .init_cmds = vendor_init,
            .init_cmds_size = sizeof(vendor_init) / sizeof(vendor_init[0]),
            .init_in_command_mode = true,
            .mipi_config = { .dsi_bus = d->bus, .dpi_config = &dpi },
        };
        const esp_lcd_panel_dev_config_t panel = {
            .reset_gpio_num = c->reset, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
            .bits_per_pixel = 24, .vendor_config = (void *)&vendor,
        };
        error = esp_lcd_new_panel_st7703(d->io, &panel, &d->panel);
    }
    if (!error) {
        solar_os_rgb_panel_clear(&d->image, d->background);
        error = solar_os_st7703_resume(d);
    }
    if (error) { (void)solar_os_st7703_destroy(d); return error; }
    d->info = (u8x8_display_info_t){.chip_enable_level = 0, .chip_disable_level = 1,
        .sck_clock_hz = 0, .tile_width = TILE_COLUMNS,
        .tile_height = TILE_ROWS, .pixel_width = WIDTH, .pixel_height = HEIGHT};
    const u8g2_cb_t *rotations[] = {U8G2_R0, U8G2_R1, U8G2_R2, U8G2_R3};
    u8g2_SetupDisplay(&d->u8g2, display_callback, u8x8_dummy_cb, u8x8_dummy_cb, u8x8_dummy_cb);
    u8g2_SetupBuffer(&d->u8g2, d->mono, d->info.tile_height,
        u8g2_ll_hvline_vertical_top_lsb, rotations[c->rotation]);
    u8g2_InitDisplay(&d->u8g2);
    *out = d;
    return ESP_OK;
}

u8g2_t *solar_os_st7703_u8g2(solar_os_st7703_t *d) { return d ? &d->u8g2 : NULL; }

static solar_os_display_rotation_t rotation(const solar_os_st7703_t *d)
{
    const u8g2_cb_t *r = d->u8g2.cb;
    return r == U8G2_R1 ? SOLAR_OS_DISPLAY_ROTATION_90 : r == U8G2_R2 ?
        SOLAR_OS_DISPLAY_ROTATION_180 : r == U8G2_R3 ? SOLAR_OS_DISPLAY_ROTATION_270 : SOLAR_OS_DISPLAY_ROTATION_0;
}

esp_err_t solar_os_st7703_frame(void *ctx, const solar_os_display_raster_t *f)
{
    solar_os_st7703_t *d = ctx;
    if (!d || !d->ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    d->mono_valid_rows = 0;
    d->surface_data = NULL;
    const solar_os_display_rotation_t r = rotation(d);
    /* Scaled indexed canvases arrive as full-panel rasters without a change
     * map. Hash eight source rows at a time instead of reconverting the panel. */
    const bool indexed_canvas = f && f->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 &&
        f->data && f->palette_rgb565 && f->palette_size >= 256U &&
        !f->x && !f->y && f->width == WIDTH && f->height == HEIGHT &&
        f->source_width && f->source_height && f->source_stride == f->source_width &&
        WIDTH % f->source_width == 0 && HEIGHT % f->source_height == 0 &&
        f->data_size >= (size_t)f->source_stride * f->source_height;
    esp_err_t error = ESP_OK;
    if (indexed_canvas) {
        const uint32_t palette_hash = hash_bytes((const uint8_t *)f->palette_rgb565,
            256U * sizeof(uint16_t));
        if (!d->frame_cached || d->frame_width != f->source_width ||
            d->frame_height != f->source_height || d->frame_rotation != r ||
            d->frame_inverted != f->palette_inverted || d->frame_palette_hash != palette_hash)
            d->frame_valid_rows = 0;
        d->frame_cached = true;
        d->frame_width = f->source_width; d->frame_height = f->source_height;
        d->frame_rotation = r; d->frame_inverted = f->palette_inverted;
        d->frame_palette_hash = palette_hash;
        const unsigned scale_y = HEIGHT / f->source_height;
        for (unsigned y = 0; y < f->source_height; y += 8U) {
            const unsigned rows = f->source_height - y < 8U ? f->source_height - y : 8U;
            const size_t offset = (size_t)y * f->source_stride;
            const uint32_t hash = hash_bytes(f->data + offset, rows * f->source_stride);
            const uint64_t bit = UINT64_C(1) << (y / 8U);
            if ((d->frame_valid_rows & bit) && d->frame_hashes[y / 8U] == hash) continue;
            solar_os_display_raster_t band = *f;
            band.data += offset; band.data_size -= offset;
            band.source_height = rows; band.y = y * scale_y; band.height = rows * scale_y;
            band.clear_background = false; /* These bands cover the entire panel. */
            error = solar_os_rgb_panel_frame(&d->image, &band, r);
            if (error) break;
            d->frame_hashes[y / 8U] = hash;
            d->frame_valid_rows |= bit;
        }
    } else {
        d->frame_cached = false;
        error = solar_os_rgb_panel_frame(&d->image, f, r);
    }
    if (!error) error = flush_changed_rows(d);
    xSemaphoreGive(d->mutex);
    return error;
}

esp_err_t solar_os_st7703_surface(void *ctx, const solar_os_display_surface_t *s)
{
    solar_os_st7703_t *d = ctx;
    if (!d || !d->ready) return ESP_ERR_INVALID_STATE;
    if (!s) return ESP_ERR_INVALID_ARG;
    /* Full-redraw apps mark every tile dirty. Reuse the raster row cache so
     * unchanged areas need only a linear source-byte hash, not tile gathering. */
    if (s->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 && s->width == WIDTH && s->height == HEIGHT &&
        s->native_width == WIDTH && s->native_height == HEIGHT && s->stride == WIDTH &&
        s->rotation == rotation(d) && s->dirty_tiles && s->tile_size == 8U &&
        s->dirty_stride >= TILE_COLUMNS && s->dirty_size >= (size_t)s->dirty_stride * TILE_ROWS) {
        bool full = true;
        for (unsigned y = 0; y < TILE_ROWS && full; y++) for (unsigned x = 0; x < TILE_COLUMNS; x++) {
            const uint8_t mask = TILE_COLUMNS * 8U > WIDTH ? (0xffU >> (TILE_COLUMNS * 8U - WIDTH)) : 0xffU;
            if ((s->dirty_tiles[(size_t)y * s->dirty_stride + x] & mask) != mask) { full = false; break; }
        }
        if (full) {
            const solar_os_display_raster_t f = {.data=s->data,.data_size=s->data_size,
                .palette_rgb565=s->palette_rgb565,.palette_size=s->palette_size,
                .source_width=WIDTH,.source_height=HEIGHT,.source_stride=WIDTH,
                .width=WIDTH,.height=HEIGHT,.format=SOLAR_OS_DISPLAY_FORMAT_INDEX8};
            return solar_os_st7703_frame(d, &f);
        }
    }
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    d->mono_valid_rows = 0;
    d->frame_cached = false;
    const uint32_t palette_hash = s->palette_rgb565 && s->palette_size >= 256U ?
        hash_bytes((const uint8_t *)s->palette_rgb565, 256U * sizeof(uint16_t)) : 0;
    const bool changed_only = d->surface_data == s->data && d->surface_stride == s->stride &&
        d->surface_rotation == s->rotation && d->surface_palette_hash == palette_hash;
    if (!changed_only && s->presented_hashes && s->hash_stride >= TILE_COLUMNS &&
        s->presented_hash_count >= (size_t)s->hash_stride * TILE_ROWS)
        for (unsigned y = 0; y < TILE_ROWS; y++)
            memset(s->presented_hashes + (size_t)y * s->hash_stride, 0, TILE_COLUMNS * sizeof(uint32_t));
    /* Dirty tiles are patches, including UI over a directly presented video. */
    esp_err_t error = solar_os_rgb_panel_surface_update(&d->image, s, true);
    if (!error) {
        d->surface_data = s->data;
        d->surface_stride = s->stride;
        d->surface_rotation = s->rotation;
        d->surface_palette_hash = palette_hash;
    }
    if (!error) error = flush_changed_rows(d);
    xSemaphoreGive(d->mutex);
    return error;
}

esp_err_t solar_os_st7703_colors(solar_os_st7703_t *d, uint32_t foreground, uint32_t background)
{
    if (!d || foreground > 0xffffff || background > 0xffffff) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    d->mono_valid_rows = 0;
    d->foreground = ((foreground >> 8) & 0xf800) | ((foreground >> 5) & 0x7e0) | ((foreground >> 3) & 0x1f);
    d->background = ((background >> 8) & 0xf800) | ((background >> 5) & 0x7e0) | ((background >> 3) & 0x1f);
    xSemaphoreGive(d->mutex);
    return ESP_OK;
}

bool solar_os_st7703_has_backlight(const solar_os_st7703_t *d) { return d && d->config.backlight >= 0; }
esp_err_t solar_os_st7703_get_brightness(const solar_os_st7703_t *d, uint8_t *percent)
{
    if (!d || !percent) return ESP_ERR_INVALID_ARG;
    if (!solar_os_st7703_has_backlight(d)) return ESP_ERR_NOT_SUPPORTED;
    *percent = d->brightness; return ESP_OK;
}
esp_err_t solar_os_st7703_set_brightness(solar_os_st7703_t *d, uint8_t percent)
{
    if (!d || percent > 100) return ESP_ERR_INVALID_ARG;
    if (!solar_os_st7703_has_backlight(d)) return ESP_ERR_NOT_SUPPORTED;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    uint8_t old = d->brightness; d->brightness = percent;
    esp_err_t error = backlight(d, d->ready && !d->sleeping);
    if (error) d->brightness = old;
    xSemaphoreGive(d->mutex);
    return error;
}
