#!/usr/bin/env python3
# Pad a QEMU-P4-profile factory image to the 16MB QEMU flash model and leave the
# 'flash' FAT partition (0xe30000, len 0x1d0000 in partitions_qemu_p4.csv) in
# erased (0xFF) state so flash_storage's mount path formats it on first boot
# (erased-gated format).
# usage: pad_p4.py [board_env] [out.bin]
import sys
board = sys.argv[1] if len(sys.argv) > 1 else 'qemu_esp32p4'
src = '.pio/build/%s/firmware.factory.bin' % board
dst = sys.argv[2] if len(sys.argv) > 2 else 'tools-run/flash_image_%s.bin' % board
data = open(src, 'rb').read()
with open(dst, 'wb') as f:
    f.write(data)
    f.truncate(16 * 1024 * 1024)
    f.seek(0xe30000)
    f.write(b'\xff' * 0x1d0000)
print('PADDED_OK %s -> %s, partition erased' % (src, dst))
