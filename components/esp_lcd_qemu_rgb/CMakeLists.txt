# Vendored espressif/esp_lcd_qemu_rgb 1.0.2 with one solar-os deviation:
# the QEMU magic check read `SYSCON_DATE_REG - 4`, which is SoC-specific and
# has no syscon header on esp32p4. The panel is QEMU-only by board policy, so
# the probe reads the device's own origin register at 0x21000000 instead.
idf_component_register(SRCS "src/esp_lcd_qemu_rgb.c"
                       INCLUDE_DIRS "interface"
                       REQUIRES "esp_lcd")
