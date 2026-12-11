# OSPTek ESP32-P4C5 dev board — MIPI-DSI panel & ESP32-C5 Wi-Fi research

Researched 2026-12-11 (web). Feeds the `osptek_p4c5` carrier profile (currently headless by
design — see boards/manifests/osptek_p4c5.toml). Claims marked **(unverified)** were not closed
against a primary source.

## 1. Display hardware on the carrier

The carrier has no soldered display — panels are optional OSPTek modules on two DSI connectors
(source: osptek/devboard-esp32p4c5_module README_EN):

- **J3 (front): 30P 0.5 mm FPC, MIPI-DSI** — pinout defined for the **YDP400BT001-V4**. Only
  D0+/−, D1+/−, CLK+/− are wired → **2 data lanes on the board** (carrier schematic V1.5,
  J3 netlist in the yuyinglcd user-guide PDF and esp-gbx schematic crop).
- **J6 (back): 15P 1.0 mm "Raspberry Pi-compatible" MIPI-DSI** — carries 2 DSI data lanes +
  clock lane, I2C (SDA=GPIO7, SCL=GPIO8), +3V3, GND only. No reset/TE/backlight lines
  (esp-gbx board doc, schematic crop 05). **No TC358762-style bridge anywhere on this board** —
  panels are native-MIPI controllers; our manifest comment "TC358762 on the RPi connector J6"
  is wrong (OSPTek's 4.3" adapter is just FPC conversion + SY7200 backlight + pull-ups,
  per its V1.0 schematic via esp-gbx).
- Backlight: **SY7200** boost (U2), EN = **GPIO20** (10k pull-up), ~39–40 mA, LED string
  10.8–13.6 V. Panel-side pins reachable via 0Ω resistors: **LCD_RST=GPIO5, LCD_TE=GPIO4,
  TP_RST=GPIO6, TP_INT=GPIO21** (esp-gbx GPIO table + carrier schematic).
- Vendor warning in their example: **J3 silkscreen pin numbering is reversed** (silkscreen "30P"
  is physical pin 1).

## 2. The supported panel: YDP400BT001-V4

Verified from the OSPTek datasheet PDF (admin.osptek.com) and repo:

| Item | Value |
|---|---|
| Model | YDP400BT001-V4 (3.95"/4.0" square, IPS, normally black, G+G capacitive touch) |
| Resolution | 720×720, RGB vertical stripe |
| Display controller | **Sitronix ST7703I** (ST7703 family; 720RGB×1600-capable driver) |
| Touch controller | **Goodix GT911** (I2C; on shared bus via J3 CTP pins) |
| FPC | 30-pin; MIPI D0/D1/CLK + CTP_* + LEDA/LEDK + VCI/IOVCC |
| DSI spec on datasheet | says "**4 lane MIPI**" |
| DSI lanes actually used | **2** — vendor example + carrier J3 wire only D0/D1/CLK (see §3) |
| Pixel format | DSI wire **24-bit RGB888** (init sets `0x3A 0x77`); ST7703 is **video-mode only**, which matches P4 (P4 MIPI-DSI supports video mode only, max **2 lanes × 1.5 Gbps**) |

Vendor panel family also lists **YDP400B001-V1** (same ST7703, **no touch**); older P4C6-era
AliExpress PDF also mentions YDP395BT008-V1. **Which module our unit shipped with is
(unverified)** — check the FPC/panel label. A community 10.1" 800×1280 **JD9366** panel kit is
in the wild for the same core board (He-YanHao repo), also 2-lane DSI.

## 3. Init sequence — where it comes from

Primary source is the vendor panel repo (GitHub org renamed its display repos to
`display-tft-*`; the Gitee-side name seen earlier was `tft-4.0-720x720-mipi-st7703`):

- Repo: https://github.com/osptek/display-tft-4inch-720x720 (CC BY 4.0; datasheets + example)
- Example: `examples/esp32p4-st7703-mipi-display-test` — **verified against ESP-IDF v6.1**
  (IDF >=6.1.0 in idf_component.yml), LVGL 9.4 + esp_lvgl_port.
- Init commands in `main/AppInit/lcd_init.cc`: "working sequence from the panel test fixture
  **ST7703_BOE3.95_testOK.c**" — full ST7703 vendor command list (B9 unlock F1 12 83, B1/B2/B3
  interface, BA=SETMIPI `0x31 0x81 …` → 2 lanes, 3A=77, 29 display-on). Uses the **official
  espressif/esp_lcd_st7703** component (vendored under components/).
- Working DSI config from the example README/code:
  **2 lanes @ 600 Mbps/lane, DPI clock 46 MHz, RGB888, HBP/HSA/HFP = 120/60/106,
  VBP/VSA/VFP = 20/4/20, video mode burst + sync pulse (IDF default), ≈59.85 Hz,
  MIPI-PHY LDO chan 3 @ 2500 mV**, reset GPIO5, TE GPIO4 (TE used via DSI VSYNC + 2 FBs,
  not GPIO TE), backlight EN GPIO20.
- Alternative panel (sold by OSPTek for J6 via a 4.3" adapter): **YDP430BT009-V1 4.3" 480×800,
  ST7102 + ST7123 touch, 2-lane DSI @ 820 Mbps** — vendor repo cited by esp-gbx as
  `gitee.com/osptek/tft-4.3-480x800-mipi-st7102` (likely renamed GitHub-side to
  `osptek/display-tft-4.3inch-480x800`); full bring-up details incl. init .h files in
  esp-gbx docs (see sources).

## 4. Upstream esp_lcd MIPI-DSI driver availability

- IDF core: `esp_lcd_mipi_dsi` / DPI panel + DBI is in **ESP-IDF ≥ 5.3 for ESP32-P4**
  (IDF programming guide "MIPI DSI Interfaced LCD"; esp-iot-solution LCD guide). P4: 2 lanes
  max, video mode only, MIPI-PHY needs 2.5 V from on-chip LDO (chan 3).
- **espressif/esp_lcd_st7703** v2.0.2 — official component, MIPI-DSI, ships
  `ST7703_PANEL_BUS_DSI_2CH_CONFIG()` and `ST7703_720_720_PANEL_60HZ_DPI_CONFIG()`; accepts a
  custom `st7703_lcd_init_cmd_t` vendor sequence → **direct fit for YDP400BT001-V4 with the
  OSPTek init list from §3**.
- Community/other: `waveshare/esp_lcd_st7703` v2.0.0; `kevincoooool/esp_lcd_st7703` (explicitly
  for the OSPTek/Yuying 4" 720×720); JD9366 (10.1" panel): `kevincoooool/esp_lcd_jd9366` +
  `esp_lcd_touch_jd9366`, `trule-star/esp_lcd_jd9366`; ST7102 (4.3" panel):
  only community `kevincoooool/esp_lcd_st7102` — no espressif namespace component (per esp-gbx).
- Touch: GT911 → standard `espressif/esp_lcd_touch_gt911` (used in Espressif's own P4 MIPI-DSI
  examples). esp-iot-solution has MIPI-DSI examples (EK79007 panel, tear-avoidance) for P4.
- Upstream Linux DRM `panel-sitronix-st7703.c` exists (RPi world) — not relevant for IDF but
  confirms ST7703 command set.

## 5. ESP32-C5: role, link, esp_hosted / esp_wifi_remote status

- ESP32-P4 has no radio. Wi-Fi 6 (2.4/5 GHz dual-band), BT 5 LE and 802.15.4 come from the
  **ESP32-C5 on the core module**, connected to the P4 **over SDIO** (vendor README_EN,
  authoritative). 9 C5 GPIOs broken out on carrier headers; slide switch S1 routes the
  CH343P UART/reset/BOOT to P4 or C5 for flashing.
- Vendor ships **prebuilt C5 coprocessor firmware: ESP-Hosted-MCU v2.12.9, SDIO transport,
  built with IDF v5.5.4**, merged bin flashed to C5 at `0x0`; advises P4-side
  `esp_hosted` ≈ 2.12.x to avoid host/slave mismatch.
- esp_hosted (espressif/esp-hosted-mcu) current state: **2.x line supported** (release/v2.x),
  **3.x actively developed** (3.1.0 in component registry); changelog confirms ESP32-C5 SDIO
  slave is supported, incl. "P4 C5/C6/C61 core board" and "P4X-C5" per-board GPIO profiles,
  and P4+C5 SDIO link-init tuning. Old issue espressif/esp-hosted-mcu#12 ("production C5 has
  no SDIO slave, QSPI only") is stale for current silicon/software.
- Techpedia slave guide: for **ESP32-C5 use esp_hosted ≥ 2.4.2, esp_wifi_remote ≥ 1.0.0,
  ESP-IDF ≥ v5.5**. P4 app uses `esp_wifi_remote` (menuconfig → Wi-Fi Remote → slave target
  esp32c5) + esp_hosted; BLE HCI also goes over esp_hosted (NimBLE/BlueDroid).
- **SDIO pin map on the OSPTek core module is (unverified)** — no public core-board schematic.
  P4 GPIO14–19 are internal to the core module (not on carrier headers) and GPIO54 ties into
  the C5 download/switch circuit (carrier V1.5 schematic via esp-gbx). esp-gbx configured
  esp_hosted as SDMMC **slot 1, 4-bit: CLK=18, CMD=19, D0–D3=14–17, reset=GPIO54** (Espressif
  P4-devkit-style defaults) and reports P4↔C5 communication works. Note this differs from
  esp_hosted's `ESP_HOSTED_P4_C5_CORE_BOARD` profile (CLK=50/CMD=51, Espressif's own core
  board) — for SolarOS we must pin-verify on our unit. Our manifest already reserves
  GPIO14–19 + 54 for this.
- QEMU-side caveat only: the older wireless-tag WTDKP4C5-S1 wiki (same P4+C5 concept,
  different board) pins esp_wifi_remote 0.14.2 / esp_hosted 2.0.13 — superseded numbers.

## 6. Implications for the SolarOS carrier profile (implemented 2026-12-11)

- Display path: done (st7703 + gt911 drivers, see boards/manifests/osptek_p4c5.toml).
- C5 path: **implemented** — vendored components/esp_hosted 2.12.9 + components/esp_wifi_remote
  1.6.1 (UPSTREAM.md files have provenance), `wifi` capability on the osptek_p4c5 board, hosted
  SDIO slot-1 defaults (D0-3 14-17, CLK 18, CMD 19, RESET 54) already match the module,
  `CONFIG_SLAVE_IDF_TARGET_ESP32C5=y` in sdkconfig.defaults.osptek_p4c5. service_espnow +
  job_espnow_link target-gated to esp32/esp32s3 (esp_wifi_remote does not forward esp_now_*).
  Host build verified; **runtime not yet verified on our unit** — needs the board connected
  (and if the C5 lacks the vendor image: S1->C5, flash
  firmware/ESP32-C5_ESP-Hosted_v2.12.9_merged_0x0.bin at 0x0).
- Fix the manifest's "TC358762 on J6" comment (§1). — done.

## Sources

- OSPTek dev board repo (EN): https://github.com/osptek/esp32-p4c5-module-dev-board/blob/main/README_EN.md
- Panel datasheet (YDP400BT001-V4, ST7703I, GT911, "4lane MIPI"): https://admin.osptek.com/uploads/YDP_400_BT_001_V4_058148418c.pdf
- Vendor panel repo + ESP32-P4 ST7703 example (init, 2-lane/600Mbps config): https://github.com/osptek/display-tft-4inch-720x720 (e.g. examples/esp32p4-st7703-mipi-display-test/main/AppInit/lcd_init.cc)
- Carrier schematic/user guide PDF with J3 netlist: https://yuyinglcd.com/ch/strapi-uploads/ESP_32_P4_Module_User_Guide_20260521_d7441e19d4.pdf
- esp-gbx board bring-up doc (J3/J6 GPIO map, 4.3" ST7102 panel, adapter schematic, SDIO/GPIO54): https://github.com/zhing2006/esp-gbx/blob/main/docs/boards/osptek_p4c5.md
- ST7703 datasheet (MIPI, video-mode only, SETMIPI lane field): https://www.ifan-display.com/wp-content/uploads/2023/09/ST7703_DS_V2.0_20200212.pdf
- espressif/esp_lcd_st7703 v2.0.2: https://components.espressif.com/components/espressif/esp_lcd_st7703
- IDF MIPI DSI API (P4): https://docs.espressif.com/projects/esp-idf/en/stable/esp32p4/api-reference/peripherals/lcd/dsi_lcd.html
- esp-iot-solution LCD guide (P4 DSI 2-lane/1.5 Gbps, video mode; component list): https://documentation.espressif.com/projects/esp-iot-solution/en/latest/display/lcd/mipi_dsi_lcd.html
- esp_hosted repo + changelog (C5 SDIO, board profiles, 2.x/3.x policy): https://github.com/espressif/esp-hosted-mcu
- ESP-Hosted slave selection (C5 versions): https://docs.espressif.com/projects/esp-techpedia/en/latest/esp-friends/solution-introduction/multimedia/application-solution/esp-hosted-mcu.html
- esp_hosted SDIO board pin defaults: https://github.com/espressif/esp-hosted-mcu/blob/main/host/mcu/eh_host_mcu_transport/Kconfig.host.sdio
- CNX Software overview (YDP400BT001-V4 720×720, connectors): https://cnx-software.com/2026-05-04/esp32-p4-esp32-c5-board-features-raspberry-pi-compatible-mipi-connectors-for-official-displays-and-camera-modules
- Community 10.1" JD9366 variant: https://github.com/He-YanHao/OSPTEK_ESP32P4C5_10.1_V3.2
