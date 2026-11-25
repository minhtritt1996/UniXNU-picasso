#!/usr/bin/env python3
"""Replace the ramdisk of an Android boot image v1 in place, keeping every other byte.

Usage: splice_bootimg.py BASE_BOOT_IMG NEW_RAMDISK OUTPUT
The new ramdisk must have exactly the size of the base ramdisk.
"""
import hashlib
import struct
import sys
from pathlib import Path

base = bytearray(Path(sys.argv[1]).read_bytes())
ramdisk = Path(sys.argv[2]).read_bytes()
out = Path(sys.argv[3])

assert base[:8] == b'ANDROID!', 'not an Android boot image'
(kernel_size, _ka, ramdisk_size, _ra, second_size, _sa, _ta, page,
 header_version, _osv) = struct.unpack_from('<10I', base, 8)
assert header_version == 1, f'header v{header_version} unsupported'
dtbo_size, = struct.unpack_from('<I', base, 1632)


def pages(n):
    return (n + page - 1) // page * page


k_off = page
r_off = k_off + pages(kernel_size)
s_off = r_off + pages(ramdisk_size)
d_off = s_off + pages(second_size)
assert len(ramdisk) == ramdisk_size, f'ramdisk size {len(ramdisk)} != {ramdisk_size}'


def image_id(img):
    h = hashlib.sha1()
    for off, size in ((k_off, kernel_size), (r_off, ramdisk_size), (s_off, second_size), (d_off, dtbo_size)):
        h.update(bytes(img[off:off + size]))
        h.update(struct.pack('<I', size))
    return h.digest()


stored = bytes(base[576:576 + 20])
assert image_id(base) == stored, 'base image id does not match the recomputed id; layout assumption wrong'
base[r_off:r_off + ramdisk_size] = ramdisk
base[576:576 + 32] = image_id(base).ljust(32, b'\0')
out.write_bytes(base)
print(f'kernel={kernel_size} ramdisk={ramdisk_size}@{r_off} page={page} sha256={hashlib.sha256(base).hexdigest()}')
