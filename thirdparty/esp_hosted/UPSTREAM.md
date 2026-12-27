# Vendored: espressif/esp_hosted 3.1.0

- Source: https://components-file.espressif.com/components/espressif/esp_hosted/3.1.0/espressif__esp_hosted-v3.1.0.zip
- sha256 (zip): 6879c4babc9c1b8888dec9a019c497980f660395950cbb0a342f95d1cbc591f0
- Repo: https://github.com/espressif/esp-hosted-mcu (tag v3.1.0; docs/, coprocessor/,
  port/, common/, tools/ kept; examples/, tests/, idf_component.yml and the
  install/export scripts removed)
- idf_component.yml removed on purpose: the vendored component is wired by
  hand; the component manager must not re-resolve it. (esp_wifi_remote is NOT
  vendored on this branch: IDF 6.1.1 absorbed it as components/esp_wifi/remote;
  its hosted backend resolves to this component by Kconfig.)

Version aligned with BMDS's thirdparty/esp_hosted 3.1.0 (commit 918feb3db) so
both OS images speak the same hosted generation. The OSPTek factory C5 slave
image is 2.12.9; a 3.x host is back-compatible with 2.x slaves (upstream
migration.md), so a factory module links without reflashing. For an exact
3.1.0/3.1.0 pair, flash a 3.1.0 coprocessor image to the C5 at 0x0.

Lives OUTSIDE components/ on purpose: PlatformIO's project-component
scanner would also glob-compile this tree with plain flags, producing empty
macro-guarded translation units (3.x relies on per-target -include of
eh_host_port_master_config.h). Registered for CMake only, via
-DEXTRA_COMPONENT_DIRS=thirdparty/esp_hosted in the osptek_p4c5 env.

Used by board osptek_p4c5 (P4 host, SDIO). Config lives in
sdkconfig.defaults.osptek_p4c5: the 3.1.0 preset ESP_HOSTED_P4X_C5_DEV_BOARD_FUNC_BOARD
locks the SDIO GPIO ranges to this carrier's module wiring (D0-3 14-17, CLK 18,
CMD 19, RESET 54). QEMU P4 profiles set CONFIG_ESP_HOSTED=n (no emulator model).

Do NOT gate the component in CMake: under PlatformIO an inserted early-return
block drops the component's REQUIRES from the exported graph even when the
branch does not execute.
