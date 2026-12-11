#include "st7703.h"
#include "solar_os_board_display.h"
#include "solar_os_display.h"
#include "solar_os_expansion.h"
#include "solar_os_memory.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    char name[SOLAR_OS_DISPLAY_TARGET_NAME_MAX];
    int ldo_channel;
    bool primary, registered;
    solar_os_st7703_t *driver;
    solar_os_board_display_t display;
} st7703_device_t;
static st7703_device_t *devices[1]; /* The P4 has a single MIPI-DSI bus. */

static esp_err_t ready(solar_os_board_display_t *b) { return b && b->ready ? ESP_OK : ESP_ERR_INVALID_STATE; }
static esp_err_t resume(solar_os_board_display_t *b)
{
    esp_err_t error = solar_os_st7703_resume(b->driver);
    b->ready = error == ESP_OK; return error;
}
static esp_err_t shutdown(solar_os_board_display_t *b)
{
    esp_err_t error = solar_os_st7703_shutdown(b->driver);
    if (!error) b->ready = false;
    return error;
}
static esp_err_t save_power(solar_os_board_display_t *b, bool enabled) { return solar_os_st7703_power_save(b->driver, enabled); }
static bool brightness_supported(const solar_os_board_display_t *b) { return solar_os_st7703_has_backlight(b->driver); }
static esp_err_t get_brightness(const solar_os_board_display_t *b, uint8_t *p) { return solar_os_st7703_get_brightness(b->driver, p); }
static esp_err_t set_brightness(solar_os_board_display_t *b, uint8_t p) { return solar_os_st7703_set_brightness(b->driver, p); }
static esp_err_t colors(solar_os_board_display_t *b, uint32_t fg, uint32_t bg) { return solar_os_st7703_colors(b->driver, fg, bg); }
static esp_err_t frame(solar_os_board_display_t *b, const solar_os_display_raster_t *f) { return solar_os_st7703_frame(b->driver, f); }
static esp_err_t surface(solar_os_board_display_t *b, const solar_os_display_surface_t *s) { return solar_os_st7703_surface(b->driver, s); }
static void deinit(solar_os_board_display_t *b)
{
    if (b && b->driver && solar_os_st7703_destroy(b->driver) == ESP_OK) {
        b->driver = NULL; b->u8g2 = NULL; b->ready = false;
    }
}
static const solar_os_board_display_ops_t ops = {
    .runtime_ready = ready, .resume = resume, .shutdown = shutdown, .deinit = deinit,
    .set_power_save = save_power, .brightness_supported = brightness_supported,
    .get_brightness = get_brightness, .set_brightness = set_brightness,
    .set_colors = colors, .present_frame = frame, .present_surface = surface,
};

static esp_err_t parse(const solar_os_expansion_binding_t *bindings, size_t count,
    solar_os_st7703_config_t *c)
{
    if (!bindings) return ESP_ERR_INVALID_ARG;
    *c = (solar_os_st7703_config_t){.reset = -1, .backlight = -1,
        .ldo_channel = 3, .backlight_active_high = true};
    for (size_t i = 0; i < count; ++i) {
        const solar_os_expansion_binding_t *b = &bindings[i];
        for (size_t j = 0; j < i; ++j)
            if (!strcmp(b->role, bindings[j].role)) return ESP_ERR_INVALID_ARG;
        if (b->kind == SOLAR_OS_EXPANSION_BINDING_GPIO) {
            int *pin = NULL;
            if (!strcmp(b->role, "reset")) pin = &c->reset;
            else if (!strcmp(b->role, "bl")) pin = &c->backlight;
            if (!pin) return ESP_ERR_INVALID_ARG;
            *pin = b->value;
        } else if (b->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER) {
            if (!strcmp(b->role, "rotation") && b->value >= 0 && b->value <= 3) c->rotation = b->value;
            else if (!strcmp(b->role, "ldo") && b->value >= 1 && b->value <= 3) c->ldo_channel = b->value;
            else {
                if (b->value != 0 && b->value != 1) return ESP_ERR_INVALID_ARG;
                if (!strcmp(b->role, "active")) c->backlight_active_high = b->value;
                else return ESP_ERR_INVALID_ARG;
            }
        } else return ESP_ERR_INVALID_ARG;
    }
    if (c->reset < 0) return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}

static esp_err_t attach(const char *name, const solar_os_expansion_binding_t *bindings, size_t count)
{
    if (!name || !name[0] || strnlen(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) >= SOLAR_OS_DISPLAY_TARGET_NAME_MAX)
        return ESP_ERR_INVALID_ARG;
    size_t slot = 1;
    for (size_t i = 0; i < 1; ++i) {
        if (devices[i] && !strcmp(devices[i]->name, name)) return ESP_ERR_INVALID_STATE;
        if (!devices[i]) slot = i;
    }
    if (slot == 1) return ESP_ERR_NO_MEM;
    solar_os_st7703_config_t c;
    esp_err_t error = parse(bindings, count, &c);
    if (error) return error;
    st7703_device_t *d = solar_os_memory_calloc(1, sizeof(*d), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "st7703.device");
    if (!d) return ESP_ERR_NO_MEM;
    strlcpy(d->name, name, sizeof(d->name));
    d->ldo_channel = c.ldo_channel;
    error = solar_os_st7703_create(&c, &d->driver);
    if (!error) {
        d->display = (solar_os_board_display_t){.ops = &ops, .driver = d->driver,
            .u8g2 = solar_os_st7703_u8g2(d->driver), .driver_name = "st7703", .controller = "ST7703",
            .width = 720, .height = 720, .round = false, .ready = true,
            .surface_formats = SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT,
            .frame_formats = SOLAR_OS_DISPLAY_FORMAT_INDEX2_BIT | SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT | SOLAR_OS_DISPLAY_FORMAT_RGB565_BIT,
            .preferred_stream_fps = 10, .max_stream_pixels_per_second = 5200000};
        d->primary = solar_os_display_target_is_board_primary(name);
        if (d->primary) error = solar_os_board_display_register_primary(&d->display);
        else {
            solar_os_display_target_t t = {.width = 720, .height = 720, .native_width = 720, .native_height = 720,
                .ready = true, .round = false, .u8g2 = d->display.u8g2, .surface_formats = d->display.surface_formats,
                .frame_formats = d->display.frame_formats, .surface_context = d->driver, .frame_context = d->driver,
                .present_surface = solar_os_st7703_surface, .present_frame = solar_os_st7703_frame,
                .preferred_stream_fps = 10, .max_stream_pixels_per_second = 5200000,
                .brightness_supported = solar_os_st7703_has_backlight(d->driver)};
            strlcpy(t.name, name, sizeof(t.name)); strlcpy(t.source, "expansion", sizeof(t.source));
            strlcpy(t.driver, "st7703", sizeof(t.driver)); strlcpy(t.controller, "ST7703", sizeof(t.controller));
            strlcpy(t.role, "aux", sizeof(t.role));
            error = solar_os_display_register_target(&t);
        }
    }
    if (error) {
        (void)solar_os_st7703_destroy(d->driver);
        solar_os_memory_free(d); return error;
    }
    d->registered = true; devices[slot] = d;
    return ESP_OK;
}

static esp_err_t detach(const char *name)
{
    if (!name) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < 1; ++i) {
        st7703_device_t *d = devices[i];
        if (!d || strcmp(name, d->name)) continue;
        esp_err_t error = ESP_OK;
        if (d->registered) error = d->primary ? solar_os_board_display_unregister_primary(&d->display) : solar_os_display_unregister_target(name);
        if (error) return error;
        d->registered = false;
        error = solar_os_st7703_destroy(d->display.driver);
        if (error) return error;
        solar_os_memory_free(d); devices[i] = NULL; return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

#define PIN(key_, required_) {.key = key_, .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = key_, .required = required_}
#define PARAM(key_, min_, max_) {.key = key_, .value_hint = #min_ ".." #max_, .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = key_, .has_value_range = true, .min_value = min_, .max_value = max_}
static const solar_os_expansion_binding_spec_t specs[] = {
    PIN("reset", true), PIN("bl", false),
    PARAM("rotation", 0, 3), PARAM("active", 0, 1), PARAM("ldo", 1, 3),
};
#undef PIN
#undef PARAM
const solar_os_expansion_driver_t solar_os_st7703_expansion_driver = {
    .name = "st7703", .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "ST7703 720x720 MIPI-DSI color display",
    .early = true,
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_GPIO | SOLAR_OS_BOARD_CAP_PSRAM,
    .binding_specs = specs, .binding_spec_count = sizeof(specs) / sizeof(specs[0]),
    .attach = attach, .detach = detach,
};
