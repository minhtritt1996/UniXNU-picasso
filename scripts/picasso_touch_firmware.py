"""Pinned stock firmware for the CSOT g7a_36_02_0c panel."""
import hashlib
import struct

NAME = 'novatek_nt36672c_g7a_fw01.bin'
SHA256 = 'ba2101484a3632f366a1a94e029b246ed12394c9f51ab59c75042ac286816ba8'
SIZE = 139264


def verify(data):
    if len(data) != SIZE or hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError('Novatek firmware differs from the pinned CSOT g7a_36_02_0c image')
    end = struct.unpack_from('<I', data)[0]
    if not 0x30 <= end <= 0x2000 or (end - 0x30) % 16:
        raise ValueError('Invalid Novatek firmware header')
    return dict(name=NAME, bytes=len(data), sha256=SHA256, version=20, panel='g7a_36_02_0c',
                golden_crc=[hex(x) for x in struct.unpack_from('<II', data, 0x18)])
