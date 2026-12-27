#include "solar_os_ft5406.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ft5406.h"
#include "solar_os_display.h"
#include "solar_os_input.h"
#include "solar_os_task.h"

#define FT5406_POLL_MS 20U
#define FT5406_TASK_STACK 3072U
#define FT5406_TASK_PRIORITY (tskIDLE_PRIORITY + 1)

typedef struct {
    bool active, pressed, swap_xy;
    volatile bool stop_requested;
    volatile bool worker_done;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address, rotation, pointer_id;
    uint16_t width, height;
    int16_t x, y;
    solar_os_input_source_t source;
    TaskHandle_t worker_task;
} ft5406_device_t;

static const char *TAG = "ft5406";
static ft5406_device_t touch;

static void worker(void *arg);

static esp_err_t parse(const solar_os_expansion_binding_t *bindings, size_t count,
                       ft5406_device_t *device)
{
    bool bus=false, addr=false, rotation=false, swap=false;
    if (!bindings || !device) return ESP_ERR_INVALID_ARG;
    for (size_t i=0; i<count; ++i) {
        const solar_os_expansion_binding_t *b=&bindings[i];
        if (b->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS && !bus) {
            strlcpy(device->bus, b->target, sizeof(device->bus)); bus=true;
        } else if (b->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS && !addr &&
                   b->role[0] == '\0' && b->value == FT5406_ADDRESS) {
            device->address=(uint8_t)b->value; addr=true;
        } else if (b->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && !swap &&
                   strcmp(b->role, "swap_xy") == 0 && b->value >= 0 && b->value <= 1) {
            device->swap_xy = b->value != 0; swap = true;
        } else if (b->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && !rotation &&
                   strcmp(b->role, "rotation") == 0 && b->value >= 0 && b->value <= 3) {
            device->rotation=(uint8_t)b->value; rotation=true;
        } else return ESP_ERR_INVALID_ARG;
    }
    return bus && addr && rotation ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static void clear(void)
{
    if (touch.source != SOLAR_OS_INPUT_SOURCE_INVALID)
        solar_os_input_source_close(touch.source);
    ft5406_deinit();
    memset(&touch, 0, sizeof(touch));
}

esp_err_t solar_os_ft5406_attach(const char *name,
    const solar_os_expansion_binding_t *bindings, size_t binding_count)
{
    if (!name || !name[0]) return ESP_ERR_INVALID_ARG;
    if (touch.active) return ESP_ERR_INVALID_STATE;
    ft5406_device_t candidate={0};
    ESP_RETURN_ON_ERROR(parse(bindings, binding_count, &candidate), TAG, "invalid bindings");
    solar_os_display_target_t target;
    if (!solar_os_display_find_target(SOLAR_OS_DISPLAY_PRIMARY_TARGET, &target) ||
        !target.width || !target.height) return ESP_ERR_NOT_FOUND;
    candidate.width=target.native_width ? target.native_width : target.width;
    candidate.height=target.native_height ? target.native_height : target.height;
    esp_err_t err = ft5406_init(candidate.bus, candidate.address);
    if (err != ESP_OK) { ft5406_deinit(); return err; }
    strlcpy(candidate.name, name, sizeof(candidate.name));
    err=solar_os_input_source_open_typed(candidate.name, SOLAR_OS_INPUT_SOURCE_TOUCH,
        SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE | SOLAR_OS_INPUT_CAP_POINTER_BUTTONS, true, &candidate.source);
    if (err != ESP_OK) { ft5406_deinit(); return err; }
    candidate.active=true;
    touch=candidate;
    if (solar_os_task_create_pinned_internal(worker, touch.name, FT5406_TASK_STACK,
            &touch, FT5406_TASK_PRIORITY, &touch.worker_task, tskNO_AFFINITY,
            SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) {
        clear();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t solar_os_ft5406_detach(const char *name)
{
    if (!touch.active || !name || strcmp(touch.name,name)) return ESP_ERR_NOT_FOUND;
    touch.stop_requested = true;
    (void)xTaskNotifyGive(touch.worker_task);
    if (!solar_os_task_wait_done(touch.worker_task, &touch.worker_done,
                                 SOLAR_OS_TASK_STOP_WAIT_MS)) {
        return ESP_ERR_TIMEOUT;
    }
    clear(); return ESP_OK;
}

static void poll_device(ft5406_device_t *device)
{
    if (device == NULL || !device->active) return;
    ft5406_sample_t raw;
    if (ft5406_read(&raw) != ESP_OK) return;
    if (!raw.valid) return;
    uint16_t x=0,y=0;
    if (raw.touched) {
        const uint16_t nw=(device->rotation&1U)?device->height:device->width;
        const uint16_t nh=(device->rotation&1U)?device->width:device->height;
        const uint16_t rx = device->swap_xy ? raw.y : raw.x;
        const uint16_t ry = device->swap_xy ? raw.x : raw.y;
        if (rx>=nw || ry>=nh) return;
        switch (device->rotation) {
        case 0: x=rx; y=ry; break;
        case 1: x=ry; y=(nw-1U)-rx; break;
        case 2: x=(nw-1U)-rx; y=(nh-1U)-ry; break;
        default: x=(nh-1U)-ry; y=rx; break;
        }
    }
    solar_os_input_pointer_action_t action;
    if (raw.touched && !device->pressed) action=SOLAR_OS_INPUT_POINTER_PRESS;
    else if (!raw.touched && device->pressed) action=SOLAR_OS_INPUT_POINTER_RELEASE;
    else if (raw.touched && (x!=(uint16_t)device->x || y!=(uint16_t)device->y))
        action=SOLAR_OS_INPUT_POINTER_MOVE;
    else return;
    const int16_t nx=raw.touched?(int16_t)x:device->x;
    const int16_t ny=raw.touched?(int16_t)y:device->y;
    solar_os_input_pointer_event_t event={
        .pointer_id=raw.touched?raw.id:device->pointer_id,
        .buttons=raw.touched?SOLAR_OS_INPUT_POINTER_BUTTON_PRIMARY:0,
        .mode=SOLAR_OS_INPUT_POINTER_ABSOLUTE, .action=action,
        .x=nx, .y=ny, .delta_x=(int16_t)(nx-device->x), .delta_y=(int16_t)(ny-device->y),
    };
    strlcpy(event.target, SOLAR_OS_DISPLAY_PRIMARY_TARGET, sizeof(event.target));
    if (solar_os_input_write_pointer(device->source,&event)==ESP_OK) {
        device->pressed=raw.touched; device->pointer_id=event.pointer_id;
        device->x=nx; device->y=ny;
    }
}

static void worker(void *arg)
{
    ft5406_device_t *device = arg;
    while (!device->stop_requested) {
        poll_device(device);
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FT5406_POLL_MS));
    }
    device->worker_done = true;
    solar_os_task_delete_internal(NULL);
}
