# Installing SolarOS on the OSPTek ESP32-P4C5 dev board

Zero-to-working guide: nothing installed on the host, firmware state of the board
unknown. Written against the repo branch `beta-p4c5` (PlatformIO Core 6.2.1,
pioarduino platform-espressif32 61.04.00 / ESP-IDF 6.1.x). Facts marked
*(bench-verified)* come from bench measurements recorded during the BMDS port
(same module, 2026-12); facts marked *(unconfirmed)* need a meter/look before
you trust them.

Target hardware: OSPTek ESP32-P4C5 module + carrier V1.5 (`devboard-esp32p4c5_module`),
plus the official Raspberry Pi 7" 800x480 touch display on the rear DSI FPC.

## 0. What you need

- The board, a **data-capable USB-C cable**, and (for the display) the Pi 7"
  FPC ribbon.
- A Linux host (other OSes work but udev steps below are Linux-specific).
- ~3 GB free disk (toolchain + framework download on first build).

## 1. Host setup from scratch (Fedora)

```bash
# Packages (dnf; python3-pip stays system-managed but we only pip inside a venv)
sudo dnf install python3 python3-virtualenv git curl

# PlatformIO Core inside a venv (Fedora blocks system-wide pip installs)
python3 -m venv ~/.platformio/penv
~/.platformio/penv/bin/pip install -U platformio   # Core 6.2.1+

# Serial permissions: udev rule + dialout group (Fedora's group for /dev/ttyACM*)
sudo curl -fsSL https://raw.githubusercontent.com/platformio/platformio-core/master/scripts/99-platformio-udev.rules \
  -o /etc/udev/rules.d/99-platformio-udev.rules
sudo udevadm control --reload-rules && sudo udevadm trigger
sudo usermod -aG dialout $USER
# then log out and back in (or plug-replug) so the group applies
```

Platform, ESP-IDF, and the RISC-V toolchain are pinned by `platformio.ini` and
download automatically on the first build — install nothing else.

## 2. Get the tree

```bash
git clone https://github.com/aerialviews007/solar_os
cd solar_os
git checkout beta-p4c5
```

The P4C5 port lives in `boards/manifests/osptek_p4c5.toml` + PlatformIO env
`osptek_p4c5`. Vendored: `thirdparty/esp_hosted` 3.1.0 (esp_wifi_remote is in-tree in
IDF 6.1.1 as `components/esp_wifi/remote`; no separate vendoring needed).
(the C5 Wi-Fi backend), `esp_lcd_tc358762` (display bridge driver).

## 3. Know the connectors before you plug anything in

This board has **one usable service port, J7** — do not expect the other USB-C
to work for flashing:

| Port/connector | What it actually is |
|---|---|
| **J7 (USB-C)** | CH343P USB-UART bridge → P4 **UART0** (TX 37 / RX 38). Console **and** flashing/download path. *(bench-verified)* |
| **J8 (USB-C)** | P4 HS-OTG data through a USB mux — **not** USB-Serial/JTAG. Flashing through J8 will hang at "Connecting…". |
| **J2 header** | The P4's USB-JTAG FS pads (GPIO24/25) only reach here; external wiring would be needed for a JTAG-USB path. Not needed — use J7. |
| **J6 (rear 15-pin 1.0 mm FPC)** | Raspberry-Pi-compatible DSI connector (clock + D0 pairs, GNDs, I2C SDA GPIO7 / SCL GPIO8, power). Shares the DSI pairs with the front 30-pin FPC — **one connector at a time**. |
| **J4 header** | VIN_5V / +3V3 / GND + spare GPIOs (see display power note). |
| **BOOT button** | GPIO35, feeds the download-mode mux. |

Console speed: **460800 baud**.

## 4. The ESP32-C5 co-processor (fresh-board check)

SolarOS runs Wi-Fi by RPC to the C5 via SDIO (P4 side slot 1: CLK 18, CMD 19,
D0–D3 14–17 — internal to the module, *(bench-verified)*). This requires the C5
to run an ESP-Hosted **slave** image at flash offset 0x0.

- OSPTek ships the module with a factory image = **ESP-Hosted-MCU v2.12.9**.
  This repo's host side is **3.1.0** (aligned with BMDS's thirdparty/esp_hosted
  3.1.0); a 3.x host is back-compatible with 2.x slaves per the upstream
  migration table, so a **factory C5 → nothing to do** (a version-warning log
  line is normal). For an exact 3.1.0/3.1.0 pair, reflash the C5 with a 3.1.0
  coprocessor image (e.g. BMDS's `coprocessor/esp32c5` build).
- Only if the C5 is blank/bricked: reflash it via the module's own download
  path — the CH343P's DTR/RTS auto-mux (U10 TS5V330 + SN74CBTLV3257), i.e. the
  **same J7 port**, esptool writing the slave image at `0x0`. Official
  procedure: OSPTek user guide flashing section
  (<https://github.com/osptek/devboard-esp32p4c5_module>, `firmware/` has the
  factory image). The P4 cannot reset or power-cycle the C5; there are no
  P4-side recovery lines. *(chip id on the bus reads 0x17 = C5 — bench-verified.)*

## 5. First flash of the P4 (unknown factory firmware on board)

1. Wire: USB-C → **J7**. Open a serial monitor at 460800 to watch the factory
   firmware boot (sanity check the cable actually carries data):
   `pio device monitor -p /dev/ttyACM0 -b 460800` (port name may vary).
2. Stop the monitor (Ctrl-]). Put the board in download mode: **hold BOOT,
   tap reset** (or unplug/replug power while holding BOOT), release BOOT.
   Monitor TX (37) should go silent/floating-idle.
3. Erase first — the board may carry any partition table, and the pitfall is a
   stale table after switching images:
   ```bash
   pio run -e osptek_p4c5 -t erase --upload-port /dev/ttyACM0
   ```
4. Build + flash:
   ```bash
   pio run -e osptek_p4c5 --upload-port /dev/ttyACM0
   ```
   Expect `SUCCESS`, then a hard reset into the new firmware.
5. Reopen the monitor at 460800. Boot milestones to see: peripherals ready →
   display/bridge init → `shell switch=ok`, then the prompt on serial
   (`user@...:/`).

If esptool sits at `Connecting.....____`: you are on J8, or not in download
mode. On this board the answer is always J7 + BOOT.

## 6. The Raspberry Pi 7" display

Plug the Pi ribbon into **J6** (rear). If the front 30-pin FPC is attached,
remove it — they share the DSI lanes.

**Power caveat (read this twice):** the Pi display expects **5 V** on the FPC
power pin. The V1.5 schematic reading recorded during the BMDS port says the
carrier feeds **+3V3** to J6, with 5 V only reachable by jumping a VIN_5V pin
on header **J4** to the connector's power pad *(which pad: unconfirmed — meter
it)*. Other board revisions reportedly carry 5 V directly. **Do this check
before flashing:** meter the J6 power pin vs GND with the board powered.
If it reads 3.3 V, jump VIN_5V → J6 power pad (thin wire; J6 pinout: power is
the pad adjacent to the GND pair at the connector edge — confirm against your
carrier's silksprint/schematic before wiring).

What a healthy boot log shows (our driver, `tc358762`):
1. ATTINY power controller probed at I2C **0x45**, reporting its firmware id
   (REG_ID `0xde` = rev 1, `0xc3` = rev 2 — both handled).
2. Bridge init over DSI generic long writes, DPI 800x480 RGB565 started.
3. Touch `ft5406` attached at I2C **0x38**.

Failure triage, in order: (a) no ATTINY reply → power rail / ribbon direction
(first thing to suspect per the caveat above); (b) ATTINY ok but no image →
DSI lane settings / front FPC still attached; (c) image but no touch → I2C
pulls on the J6 pair, verify SDA 7 / SCL 8 are free.

Backlight: driven through the ATTINY (brightness control), no separate PWM
jumper needed on this port.

## 7. Test checklist (from the serial shell)

```text
wifi status          # esp_hosted link up; expect slave = ESP32-C5 (id 0x17),
                      # factory FW 2.12.9 against this 3.1.0 host (version warning ok)
wifi scan            # SSID list over the C5
wifi connect MYSSID MYKEY
network status       # sta0 interface with DHCP IP
ping 1.1.1.1
ping dns.google      # DNS path
netscan 192.168.1.1  # optional TCP port sweep
```

Display/touch smoke test: the desktop + console render on the 7" panel; drag a
finger through the shell area and confirm the cursor/keys follow (FT5406 is
polled on I2C — no INT line is used on this flex).

Storage: internal flash FAT is mounted at `/` — `ls`, `cat`, `cp`, `mkdir`
exercise it; files survive reboot.

USB ports (J8 / USB-A host): **not** part of the port yet (BMDS leaves
`usbHost` as a bench item). Don't expect anything from them.

## 8. QEMU (optional, host-side rehearsal)

`pio run -e osptek_p4c5_qemu` builds an emulator profile: emulated 480x320
panel (qemu-rgb), HID input, slirp networking. It rehearses shell/UI/network
layers only — QEMU has no SDIO/C5 model, so **C5 Wi-Fi and the TC358762
display path cannot be exercised there**. Run via `tools-run/run_p4.sh`
(padded image: `python pad_p4.py osptek_p4c5_qemu`).

## 9. Known-good reference numbers

| Item | Value |
|---|---|
| Console | UART0 460800, via J7 (CH343P) |
| Flash path | esptool over J7 UART, BOOT-button download mode |
| C5 SDIO (P4 side) | slot 1: CLK 18, CMD 19, D0–3 = 14,15,16,17 |
| Hosted stack | host 3.1.0 (repo) / slave OSPTek factory 2.12.9 at 0x0 (back-compatible pair) |
| Display I2C | ATTINY 0x45, FT5406 0x38 (SDA GPIO7 / SCL GPIO8 on J6) |
| Display link | 1 DSI lane @ 600 Mbps, DPI 26 MHz, 800x480 RGB565 |
| Flash size | 16 MB, `partitions_16mb_single.csv` |
