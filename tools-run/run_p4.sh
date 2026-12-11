#!/bin/bash
# Launch SolarOS ESP32-P4 (writerdeck) under the patched riscv32 QEMU.
# Separate prefix/socket/hostfs-root from the ESP32-S3 emulator on purpose.
set -euo pipefail

QHOME=$HOME/.local/share/qemu-esp
ROOT=/home/elliot/.hermes/cache/scratch/solar_os
BUILD=$ROOT/.pio/build/qemu_esp32p4
STORAGE=$ROOT/tools-run/qemu-storage-p4
mkdir -p "$STORAGE"

export LD_LIBRARY_PATH=$QHOME/libs/usr/lib64:${LD_LIBRARY_PATH:-}
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy

nohup $QHOME/patched-p4/bin/qemu-system-riscv32 \
    -machine esp32p4 \
    -m 32M \
    -drive file=$ROOT/tools-run/flash_image_p4.bin,if=mtd,format=raw \
    -nic user,model=open_eth,hostfwd=tcp:127.0.0.1:18082-10.0.2.15:80 \
    -display sdl \
    -chardev socket,id=ser0,host=127.0.0.1,port=44445,server=on,wait=on -serial chardev:ser0 \
    -monitor unix:$BUILD/qemu-mon-p4.sock,server,nowait \
    -global solar-os-hostfs.root=$STORAGE \
    -global solar-os-input.absolute=on \
    "$@" >"$ROOT/tools-run/p4-serial.log" 2>&1 &
disown
