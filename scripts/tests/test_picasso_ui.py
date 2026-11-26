#!/usr/bin/env python3
import base64
import importlib.util
import struct
import zlib
from pathlib import Path

spec = importlib.util.spec_from_file_location('picasso_ui', Path(__file__).resolve().parents[1] / 'picasso-ui.py')
ui = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ui)


def frame_lines(payload, width=2, height=2, chunk=None):
    chunk = chunk or ui.SHOT_CHUNK
    out = [f'PICASSO_SHOT 7 {width} {height} rgb565le {len(payload)} {ui.crc32(payload):08x} {(len(payload)+ui.SHOT_CHUNK-1)//ui.SHOT_CHUNK}']
    for offset in range(0, len(payload), chunk):
        encoded = base64.b64encode(payload[offset:offset+chunk]).decode()
        out.append(f'PICASSO_SHOT_D 7 {offset//ui.SHOT_CHUNK} {offset:08x} {encoded}')
    out.append(f'PICASSO_SHOT_END 7 {len(payload)} {ui.crc32(payload):08x}')
    return out


def test_coordinates():
    assert ui.touch_x(0) == 0
    assert ui.touch_y(0) == 0
    assert ui.touch_x(540) == 15240
    assert ui.touch_y(1200) == 10160
    assert ui.touch_x(1079) < 30480
    assert ui.touch_y(2399) < 20320
    assert ui.touch_x(9999) == ui.touch_x(1079)


def test_frame_decoder():
    payload = bytes(range(16)) * 30
    w,h,fmt,decoded = ui.parse_shot_lines(frame_lines(payload))
    assert (w,h,fmt,decoded) == (2,2,'rgb565le',payload)


def test_noisy_prefix_and_gap_detection():
    payload = bytes(range(16))
    lines = frame_lines(payload)
    lines[1] = 'junk-prefix-' + lines[1]
    w,h,fmt,decoded = ui.parse_shot_lines(lines)
    assert decoded == payload
    broken = frame_lines(payload)
    del broken[1]
    try:
        ui.parse_shot_lines(broken)
    except ui.UIError as error:
        assert 'missing' in str(error)
    else:
        raise AssertionError('gap was not detected')


def test_rgb565_and_png():
    # Pure red, green, blue, white in little-endian RGB565.
    payload = struct.pack('<HHHH', 0xf800, 0x07e0, 0x001f, 0xffff)
    rgb = ui.rgb565le_to_rgb888(payload, 2, 2)
    assert rgb == bytes([255,0,0, 0,255,0, 0,0,255, 255,255,255])
    out = Path('/tmp/picasso-ui-test.png')
    ui.write_png(out, 2, 2, rgb)
    data = out.read_bytes()
    assert data.startswith(b'\x89PNG\r\n\x1a\n')
    # Parse IDAT and verify filtered scanlines inflate to the expected RGB rows.
    pos = 8
    compressed = b''
    while pos < len(data):
        size, kind = struct.unpack('>I4s', data[pos:pos+8]); pos += 8
        chunk = data[pos:pos+size]; pos += size + 4
        if kind == b'IDAT': compressed += chunk
    assert zlib.decompress(compressed) == b'\x00' + rgb[:6] + b'\x00' + rgb[6:]


def test_keyboard_sequence():
    assert ui.key_sequence('a')[-1][2] == 'a'
    upper = ui.key_sequence('A')
    assert [item[2] for item in upper] == ['shift', 'a']
    digit = ui.key_sequence('2')
    assert [item[2] for item in digit] == ['123', '2']
    assert ui.key_sequence('!')[-1][2] == '!'
    assert ui.key_sequence(' ')[-1][2] == 'space'
    assert ui.KEYS[('letters','123')] == (66, 2118)


if __name__ == '__main__':
    test_coordinates(); test_frame_decoder(); test_noisy_prefix_and_gap_detection(); test_rgb565_and_png(); test_keyboard_sequence()
    print('PASS picasso-ui coordinate, frame decoder, PNG and keyboard tests')
