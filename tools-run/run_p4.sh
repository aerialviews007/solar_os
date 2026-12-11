#!/bin/bash
# Launch SolarOS ESP32-P4 (writerdeck) under the patched riscv32 QEMU.
# Separate prefix/socket/hostfs-root from the ESP32-S3 emulator on purpose.
set -euo pipefail

QHOME=$HOME/.local/share/qemu-esp
ROOT=${ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
# Board env under .pio/build (qemu_esp32p4 = generic P4 profile,
# osptek_p4c5_qemu = OSPTek carrier bring-up profile).
BOARD=${BOARD:-qemu_esp32p4}
BUILD=$ROOT/.pio/build/$BOARD
IMG=${IMG:-$ROOT/tools-run/flash_image_p4.bin}
MON_SOCK=${MON_SOCK:-$BUILD/qemu-mon-p4.sock}
SERIAL_PORT=${SERIAL_PORT:-44445}
HOSTFWD=${HOSTFWD:-tcp:127.0.0.1:18082-10.0.2.15:80}
STORAGE=${STORAGE:-$ROOT/tools-run/qemu-storage-p4}
mkdir -p "$STORAGE"

export LD_LIBRARY_PATH=$QHOME/libs/usr/lib64:${LD_LIBRARY_PATH:-}
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy

nohup $QHOME/patched-p4/bin/qemu-system-riscv32 \
    -machine esp32p4 \
    -m 32M \
    -drive file=$IMG,if=mtd,format=raw \
    -nic user,model=open_eth,hostfwd=$HOSTFWD \
    -display sdl \
    -chardev socket,id=ser0,host=127.0.0.1,port=$SERIAL_PORT,server=on,wait=on -serial chardev:ser0 \
    -monitor unix:$MON_SOCK,server,nowait \
    -global solar-os-hostfs.root=$STORAGE \
    -global solar-os-input.absolute=on \
    "$@" >"$ROOT/tools-run/p4-serial-$BOARD.log" 2>&1 &
disown
