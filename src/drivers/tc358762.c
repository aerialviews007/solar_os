/* Raspberry Pi 7" 800x480 display (TC358762 DSI-DPI bridge + ATTINY power
 * controller) for SolarOS. Structure follows drivers/st7703.c: one PSRAM
 * RGB565 frame buffer fed through the DPI panel, u8g2 mono text layer, and
 * dirty-row banding on the flush path. The bridge itself is brought up by
 * components/esp_lcd_tc358762 (power sequence + register init). */
#include "tc358762.h"

#include <stddef.h>
#include <string.h>
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_tc358762.h"
#include "esp_ldo_regulator.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "solar_os_buses.h"
#include "solar_os_memory.h"
#include "solar_os_rgb_panel_buffer.h"

#define WIDTH 800U
#define HEIGHT 480U
#define ROW_ALIGNMENT 4U
#define TILE_COLUMNS ((WIDTH + 7U) / 8U)
#define TILE_ROWS ((HEIGHT + 7U) / 8U)
#define DSI_LANE_BIT_RATE_MBPS 600U
#define DPI_CLOCK_MHZ 26.0f

/* Timing of the stock RPi firmware modeline (about 26 MHz pixel clock,
 * 849x510 total, ~60 Hz). The bridge's DPI timing generator already carries
 * this geometry, so the host video stream must match it. */
static esp_err_t backlight(solar_os_tc358762_t *d, bool enabled);

struct solar_os_tc358762 {
    solar_os_tc358762_config_t config;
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

/* The backlight lives in the ATTINY's PWM register; percent 0..100 scales to
 * the 0..255 duty the power controller takes. */
static esp_err_t backlight(solar_os_tc358762_t *d, bool enabled)
{
    if (!d->panel) return ESP_OK;
    const uint32_t duty = enabled ? (255UL * d->brightness) / 100UL : 0UL;
    return esp_lcd_panel_tc358762_set_brightness(d->panel, (uint8_t)duty);
}

static esp_err_t flush_rows(solar_os_tc358762_t *d, uint16_t first, uint16_t end)
{
    return esp_lcd_panel_draw_bitmap(d->panel, 0, first, WIDTH, end,
        d->image.pixels + (size_t)first * WIDTH * 2U);
}

static bool rows_dirty(const solar_os_tc358762_t *d, uint16_t y)
{
    return (d->dirty_rows[y / 8U] & (0x0fU << (y & 7U))) != 0;
}

static esp_err_t flush_changed_rows(solar_os_tc358762_t *d)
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

static solar_os_tc358762_t *from_u8x8(u8x8_t *u)
{
    return (solar_os_tc358762_t *)((uint8_t *)u - offsetof(solar_os_tc358762_t, u8g2) - offsetof(u8g2_t, u8x8));
}

static uint32_t hash_bytes(const uint8_t *data, size_t size)
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < size; i++) hash = (hash ^ data[i]) * UINT32_C(16777619);
    return hash;
}

static uint8_t display_callback(u8x8_t *u, uint8_t message, uint8_t count, void *arg)
{
    solar_os_tc358762_t *d = from_u8x8(u);
    if (message == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
        u8x8_d_helper_display_setup_memory(u, &d->info); return 1;
    }
    if (message == U8X8_MSG_DISPLAY_INIT) return d->ready;
    if (message == U8X8_MSG_DISPLAY_SET_POWER_SAVE) {
        d->last_error = solar_os_tc358762_power_save(d, count != 0);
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

esp_err_t solar_os_tc358762_resume(solar_os_tc358762_t *d)
{
    if (!d || !d->panel) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    d->ready = false;
    d->mono_valid_rows = 0;
    d->surface_data = NULL;
    d->frame_cached = false;
    esp_err_t error = backlight(d, false);
    /* The component's reset powers the ATTINY rails down and init re-runs the
     * full power-on, bridge register load and video start. */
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

esp_err_t solar_os_tc358762_power_save(solar_os_tc358762_t *d, bool enabled)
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

esp_err_t solar_os_tc358762_shutdown(solar_os_tc358762_t *d)
{
    if (!d) return ESP_OK;
    esp_err_t error = solar_os_tc358762_power_save(d, true);
    if (error) return error;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    /* Keep the ATTINY PWM explicitly at zero so a sleeping display draws no
     * backlight current. */
    error = backlight(d, false);
    d->ready = false;
    xSemaphoreGive(d->mutex);
    return error;
}

esp_err_t solar_os_tc358762_destroy(solar_os_tc358762_t *d)
{
    if (!d) return ESP_OK;
    if (d->panel) {
        const esp_err_t error = esp_lcd_panel_del(d->panel); /* powers down, deletes the DPI panel */
        if (error) return error;
        d->panel = NULL;
    }
    if (d->io) {
        const esp_err_t error = esp_lcd_panel_io_del(d->io);
        if (error) return error;
        d->io = NULL;
    }
    if (d->bus) {
        const esp_err_t error = esp_lcd_del_dsi_bus(d->bus);
        if (error) return error;
        d->bus = NULL;
    }
    if (d->ldo) { (void)esp_ldo_release_channel(d->ldo); d->ldo = NULL; }
    solar_os_memory_free(d->mono);
    solar_os_memory_free(d->image.pixels);
    if (d->mutex) vSemaphoreDelete(d->mutex);
    solar_os_memory_free(d);
    return ESP_OK;
}

esp_err_t solar_os_tc358762_create(const solar_os_tc358762_config_t *c, solar_os_tc358762_t **out)
{
    if (!c || !out || c->rotation > 3 || c->ldo_channel < 1 || c->ldo_channel > 3 ||
        !c->i2c_bus[0]) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    solar_os_tc358762_t *d = solar_os_memory_calloc(1, sizeof(*d), SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "tc358762.state");
    if (!d) return ESP_ERR_NO_MEM;
    d->config = *c;
    if (!d->config.i2c_address) d->config.i2c_address = TC358762_ATTINY_ADDRESS;
    d->background = 0xffff; d->brightness = 100;
    d->mutex = xSemaphoreCreateMutexStatic(&d->mutex_storage);
    d->image = (solar_os_rgb_panel_buffer_t){.width = WIDTH, .height = HEIGHT,
        .dirty_rows = d->dirty_rows};
    d->image.pixels = solar_os_memory_alloc(WIDTH * HEIGHT * 2U,
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "tc358762.frame");
    d->mono = solar_os_memory_calloc(TILE_COLUMNS * TILE_ROWS, 8U,
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "tc358762.text");
    esp_err_t error = d->image.pixels && d->mono && d->mutex ? ESP_OK : ESP_ERR_NO_MEM;
    /* The MIPI-DSI PHY needs 2.5 V from an on-chip LDO channel (chan 3 on the
     * OSPTek module; vendor examples refuse to power up without it). */
    if (!error) {
        const esp_ldo_channel_config_t ldo_config = {
            .chan_id = c->ldo_channel, .voltage_mv = 2500,
        };
        error = esp_ldo_acquire_channel(&ldo_config, &d->ldo);
    }
    if (!error) {
        /* The bridge recovers its pixel clock from the DSI clock lane, so the
         * lane stays high speed between packets. One data lane carries the
         * whole 800x480 RGB565 stream (about 52 MB/s at 26 MHz). */
        const esp_lcd_dsi_bus_config_t bus = {
            .bus_id = 0, .num_data_lanes = 1, .lane_bit_rate_mbps = DSI_LANE_BIT_RATE_MBPS,
            .flags.clock_lane_force_hs = true,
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
         * scan reads; a second FB would show stale rows on every flip.
         * Video mode matches the stock firmware: non-burst with sync pulses. */
        static const esp_lcd_dpi_panel_config_t dpi = {
            .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
            .dpi_clock_freq_mhz = DPI_CLOCK_MHZ,
            .virtual_channel = 0,
            .in_color_format = LCD_COLOR_FMT_RGB565,
            .out_color_format = LCD_COLOR_FMT_RGB565,
            .num_fbs = 1,
            .video_burst_type = MIPI_DSI_VIDEO_NON_BURST_WITH_SYNC_PULSES,
            .video_timing = {
                .h_size = WIDTH, .v_size = HEIGHT,
                .hsync_back_porch = 46, .hsync_pulse_width = 2, .hsync_front_porch = 1,
                .vsync_back_porch = 21, .vsync_pulse_width = 2, .vsync_front_porch = 7,
            },
        };
        i2c_master_bus_handle_t bus_handle;
        int port = -1;
        /* The expansion service holds the i2c lease for the device lifetime;
         * the bridge component adds its ATTINY device to this handle. */
        if (!error) error = solar_os_bus_i2c_get_handle(c->i2c_bus, &bus_handle, &port);
        const tc358762_vendor_config_t vendor = {
            .mipi_config = { .dsi_bus = d->bus, .dpi_config = &dpi },
            .i2c_bus = bus_handle,
            .i2c_address = d->config.i2c_address,
        };
        if (!error) {
            const esp_lcd_panel_dev_config_t panel = {
                .reset_gpio_num = -1, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
                .bits_per_pixel = 24, .vendor_config = (void *)&vendor,
            };
            error = esp_lcd_new_panel_tc358762(d->io, &panel, &d->panel);
        }
    }
    if (!error) {
        solar_os_rgb_panel_clear(&d->image, d->background);
        error = solar_os_tc358762_resume(d);
    }
    if (error) { (void)solar_os_tc358762_destroy(d); return error; }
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

u8g2_t *solar_os_tc358762_u8g2(solar_os_tc358762_t *d) { return d ? &d->u8g2 : NULL; }

static solar_os_display_rotation_t rotation(const solar_os_tc358762_t *d)
{
    const u8g2_cb_t *r = d->u8g2.cb;
    return r == U8G2_R1 ? SOLAR_OS_DISPLAY_ROTATION_90 : r == U8G2_R2 ?
        SOLAR_OS_DISPLAY_ROTATION_180 : r == U8G2_R3 ? SOLAR_OS_DISPLAY_ROTATION_270 : SOLAR_OS_DISPLAY_ROTATION_0;
}

esp_err_t solar_os_tc358762_frame(void *ctx, const solar_os_display_raster_t *f)
{
    solar_os_tc358762_t *d = ctx;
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

esp_err_t solar_os_tc358762_surface(void *ctx, const solar_os_display_surface_t *s)
{
    solar_os_tc358762_t *d = ctx;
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
            return solar_os_tc358762_frame(d, &f);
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

esp_err_t solar_os_tc358762_colors(solar_os_tc358762_t *d, uint32_t foreground, uint32_t background)
{
    if (!d || foreground > 0xffffff || background > 0xffffff) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    d->mono_valid_rows = 0;
    d->foreground = ((foreground >> 8) & 0xf800) | ((foreground >> 5) & 0x7e0) | ((foreground >> 3) & 0x1f);
    d->background = ((background >> 8) & 0xf800) | ((background >> 5) & 0x7e0) | ((background >> 3) & 0x1f);
    xSemaphoreGive(d->mutex);
    return ESP_OK;
}

bool solar_os_tc358762_has_backlight(const solar_os_tc358762_t *d) { return d && d->panel; }
esp_err_t solar_os_tc358762_get_brightness(const solar_os_tc358762_t *d, uint8_t *percent)
{
    if (!d || !percent) return ESP_ERR_INVALID_ARG;
    if (!solar_os_tc358762_has_backlight(d)) return ESP_ERR_NOT_SUPPORTED;
    *percent = d->brightness; return ESP_OK;
}
esp_err_t solar_os_tc358762_set_brightness(solar_os_tc358762_t *d, uint8_t percent)
{
    if (!d || percent > 100) return ESP_ERR_INVALID_ARG;
    if (!solar_os_tc358762_has_backlight(d)) return ESP_ERR_NOT_SUPPORTED;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    uint8_t old = d->brightness; d->brightness = percent;
    esp_err_t error = backlight(d, d->ready && !d->sleeping);
    if (error) d->brightness = old;
    xSemaphoreGive(d->mutex);
    return error;
}
