# Vendored: espressif/esp_hosted 2.12.9

- Source: https://components-file.espressif.com/components/espressif/esp_hosted/2.12.9/espressif__esp_hosted-v2.12.9.zip
- sha256 (zip): d273041d4dd1f921308a777248a0af2ad715674806520b97d79d7166e2eccb34
- Repo: https://github.com/espressif/esp-hosted-mcu (docs/, slave/, tools/ kept; examples/ removed)
- idf_component.yml removed on purpose: vendored pair (esp_hosted + esp_wifi_remote) is wired by
  hand; the component manager must not re-resolve it.

Version pinned to the C5 slave firmware OSPTek pre-flashes on the P4C5 module:
../devboard-esp32p4c5_module/firmware/ESP32-C5_ESP-Hosted_v2.12.9_merged_0x0.bin
(host and slave esp-hosted protocol versions must match).

Used by board osptek_p4c5 (P4 host, SDIO transport; Kconfig defaults for IDF_TARGET_ESP32P4
slot 1 are exactly this carrier's module wiring: D0-3 14-17, CLK 18, CMD 19, RESET 54).
