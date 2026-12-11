# Vendored: espressif/esp_wifi_remote 1.6.1

- Source: https://components-file.espressif.com/components/espressif/esp_wifi_remote/1.6.1/espressif__esp_wifi_remote-v1.6.1.zip
- sha256 (zip): 5c7c32f0c189061450f7e47299577e0b8611b7331209748e4abba1542dd2f4b9
- Repo: https://github.com/espressif/esp-wifi-remote (examples/, test/ removed)
- idf_component.yml removed on purpose: vendored pair (esp_hosted + esp_wifi_remote) is wired by
  hand; the component manager must not re-resolve it.

On IDF <6 targets without a radio (esp32p4), this component's CMakeLists replaces the esp_wifi
component's sources with idf_v5.5/esp_wifi_with_remote.c: the esp_wifi_* API becomes RPC over
esp_hosted (SDIO) to the co-processor. Pairs with ../esp_hosted 2.12.9; the Kconfig symbols
SLAVE_IDF_TARGET_* that esp_hosted depends on come from here.

LOCAL PATCH (Kconfig only): ESP_WIFI_REMOTE_ENABLED defaults to y on every radio-less target
upstream; we gate the default to IDF_TARGET_ESP32P4 so the S3/esp32 builds keep their old
config resolution. Do NOT touch the CMakeLists structure (no early-return/gate blocks):
under PlatformIO pioarduino 55.x that silently drops this component's REQUIRES from the
exported component graph (component then compiles without esp_wifi/esp_netif include dirs,
even when the inserted branch does not execute). Turn the pair off per board via
sdkconfig.defaults lines instead (see sdkconfig.defaults.qemu_esp32p4).
