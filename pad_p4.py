#!/usr/bin/env python3
# Pad qemu_esp32p4 factory image to the 16MB QEMU flash model and leave the
# 'flash' FAT partition (0xe30000, len 0x1d0000) in erased (0xFF) state so
# flash_storage's mount path formats it on first boot (erased-gated format).
src = '.pio/build/qemu_esp32p4/firmware.factory.bin'
dst = 'tools-run/flash_image_p4.bin'
data = open(src, 'rb').read()
with open(dst, 'wb') as f:
    f.write(data)
    f.truncate(16 * 1024 * 1024)
    f.seek(0xe30000)
    f.write(b'\xff' * 0x1d0000)
print('PADDED_OK partition erased')
