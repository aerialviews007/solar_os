#include "solar_os_ft5406.h"
#include "ft5406.h"

static const int addresses[] = {FT5406_ADDRESS};
static const solar_os_expansion_binding_spec_t specs[] = {
    {.key="i2c", .value_hint="bus", .kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .required=true},
    {.key="addr", .value_hint="0x38", .kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .required=true, .allowed_values=addresses, .allowed_value_count=1},
    {.key="rotation", .value_hint="0..3", .kind=SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role="rotation", .required=true, .has_value_range=true, .min_value=0, .max_value=3},
    {.key="swap_xy", .value_hint="0|1", .kind=SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role="swap_xy", .has_value_range=true, .min_value=0, .max_value=1},
};
const solar_os_expansion_driver_t solar_os_ft5406_expansion_driver = {
    .name = "ft5406",
    .category = SOLAR_OS_EXPANSION_CATEGORY_INPUT,
    .summary="capacitive touch (FT5x06, Raspberry Pi 7\" display)",
    .required_capabilities=SOLAR_OS_BOARD_CAP_EXPANSION_I2C | SOLAR_OS_BOARD_CAP_GFX,
    .probe_supported=true, .binding_specs=specs,
    .binding_spec_count=sizeof(specs)/sizeof(specs[0]),
    .attach=solar_os_ft5406_attach, .detach=solar_os_ft5406_detach,
};
