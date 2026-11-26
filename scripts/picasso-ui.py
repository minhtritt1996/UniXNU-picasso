#!/usr/bin/env python3
"""Remote iOS UI automation for the Picasso CDC console.

Commands: shot out.png, tap x y, swipe x1 y1 x2 y2 ms, type TEXT, wait-change.
The implementation has no third-party dependency; PNG writing and RGB565
decoding are local so the frame decoder is directly host-testable.
"""
import argparse
import base64
import fcntl
import os
from pathlib import Path
import re
import select
import struct
import sys
import termios
import time
import zlib

WIDTH, HEIGHT = 1080, 2400
SHOT_CHUNK = 360
# The kernel prefixes every frame with a monotonically increasing id and every
# binary chunk with a sequence number. The expressions intentionally use
# search(), not match(): when the lossy console mirror drops a newline a chunk
# can still be recovered after unrelated prefix bytes on the same host line.
HEADER_RE = re.compile(r'PICASSO_SHOT (\d+) (\d+) (\d+) rgb565le (\d+) ([0-9a-fA-F]{8}) (\d+)')
DATA_RE = re.compile(r'PICASSO_SHOT_([DR]) (\d+) (\d+) ([0-9a-fA-F]{8}) ([A-Za-z0-9+/=]+)')
END_RE = re.compile(r'PICASSO_SHOT_END (\d+) (\d+) ([0-9a-fA-F]{8})')
ABORT_RE = re.compile(r'PICASSO_SHOT_ABORT\b')
RERR_RE = re.compile(r'PICASSO_SHOT_RERR\b')


class UIError(RuntimeError):
    pass


def configure_serial(fd):
    attrs = termios.tcgetattr(fd)
    attrs[0] = attrs[1] = attrs[3] = 0
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[4] = attrs[5] = termios.B115200
    attrs[6][termios.VMIN] = attrs[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    wanted = termios.TIOCM_DTR | termios.TIOCM_RTS
    fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack('I', wanted))


def crc32(data):
    return zlib.crc32(data) & 0xffffffff


def rgb565le_to_rgb888(data, width, height):
    expected = width * height * 2
    if len(data) != expected:
        raise UIError(f'RGB565 payload is {len(data)} bytes, expected {expected}')
    out = bytearray(width * height * 3)
    for i in range(width * height):
        value = data[2 * i] | (data[2 * i + 1] << 8)
        r5 = (value >> 11) & 31
        g6 = (value >> 5) & 63
        b5 = value & 31
        at = i * 3
        out[at] = (r5 << 3) | (r5 >> 2)
        out[at + 1] = (g6 << 2) | (g6 >> 4)
        out[at + 2] = (b5 << 3) | (b5 >> 2)
    return bytes(out)


def png_chunk(kind, payload):
    return struct.pack('>I', len(payload)) + kind + payload + struct.pack('>I', crc32(kind + payload))


def write_png(path, width, height, rgb):
    rows = bytearray()
    stride = width * 3
    for y in range(height):
        rows.append(0)
        rows.extend(rgb[y * stride:(y + 1) * stride])
    header = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    encoded = zlib.compress(bytes(rows), 6)
    png = b'\x89PNG\r\n\x1a\n' + png_chunk(b'IHDR', header) + png_chunk(b'IDAT', encoded) + png_chunk(b'IEND', b'')
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(png)


def touch_x(x):
    x = max(0, min(WIDTH - 1, int(x)))
    return x * 30480 // WIDTH


def touch_y(y):
    y = max(0, min(HEIGHT - 1, int(y)))
    return y * 20320 // HEIGHT


def new_shot_state():
    return {'header': None, 'pieces': {}, 'ended': False, 'abort': None, 'rerr': False, 'source': None}


def scan_shot_line(line, state):
    """Scan one host line, recovering framed data even after a lost newline."""
    if 'PICASSO_SHOT_SOURCE' in line:
        state['source'] = line.strip()
    match = HEADER_RE.search(line)
    if match:
        state['header'] = {
            'id': int(match.group(1)), 'width': int(match.group(2)), 'height': int(match.group(3)),
            'size': int(match.group(4)), 'crc': int(match.group(5), 16), 'chunks': int(match.group(6)),
        }
        state['pieces'] = {}
        state['ended'] = False
        return
    header = state.get('header')
    match = DATA_RE.search(line)
    if match and header and int(match.group(2)) == header['id']:
        offset = int(match.group(4), 16)
        sequence = int(match.group(3))
        if offset % SHOT_CHUNK == 0 and sequence == offset // SHOT_CHUNK:
            try:
                piece = base64.b64decode(match.group(5), validate=True)
            except ValueError:
                return
            if len(piece) <= SHOT_CHUNK:
                state['pieces'][offset] = piece
        return
    match = END_RE.search(line)
    if match and header and int(match.group(1)) == header['id']:
        state['ended'] = True
        state['end_size'] = int(match.group(2))
        state['end_crc'] = int(match.group(3), 16)
        return
    if ABORT_RE.search(line):
        state['abort'] = line.strip()
    if RERR_RE.search(line):
        state['rerr'] = True


def shot_missing(state):
    header = state.get('header')
    if not header:
        return []
    missing = []
    for sequence in range(header['chunks']):
        offset = sequence * SHOT_CHUNK
        expected = min(SHOT_CHUNK, header['size'] - offset)
        piece = state['pieces'].get(offset)
        if expected <= 0 or piece is None or len(piece) != expected:
            missing.append((offset, expected))
    return missing


def assemble_shot(state):
    header = state.get('header')
    if not header or not state.get('ended'):
        raise UIError('incomplete PICASSO_SHOT frame')
    missing = shot_missing(state)
    if missing:
        raise UIError(f'frame is missing {len(missing)} chunks, first at {missing[0][0]}')
    payload = bytearray()
    for sequence in range(header['chunks']):
        payload.extend(state['pieces'][sequence * SHOT_CHUNK])
    if len(payload) != header['size'] or len(payload) != state.get('end_size'):
        raise UIError(f'frame payload is {len(payload)} bytes, expected {header["size"]}')
    if crc32(payload) != header['crc'] or crc32(payload) != state.get('end_crc'):
        raise UIError('frame crc mismatch')
    return header['width'], header['height'], 'rgb565le', bytes(payload)


def parse_shot_lines(lines):
    """Decode one framed shot from iterable text lines; return (w,h,fmt,payload)."""
    state = new_shot_state()
    for raw in lines:
        scan_shot_line(raw.strip('\r\n'), state)
    if state.get('abort'):
        raise UIError(state['abort'])
    return assemble_shot(state)


class PicassoUI:
    def __init__(self, port):
        self.port = port
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        configure_serial(self.fd)
        self.pending = b''
        self.line_count = 0
        self.collected = []
        self.last_shot_source = None

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def write_command(self, command):
        data = (command + '\r\n').encode('ascii')
        view = memoryview(data)
        while view:
            try:
                written = os.write(self.fd, view)
            except BlockingIOError:
                select.select([], [self.fd], [], 0.25)
                continue
            if written <= 0:
                raise UIError('serial write returned zero')
            view = view[written:]

    def lines_until(self, predicate, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            wait = min(0.25, max(0, deadline - time.monotonic()))
            try:
                ready, _, _ = select.select([self.fd], [], [], wait)
            except OSError as error:
                raise UIError(f'serial read failed: {error}') from error
            if not ready:
                continue
            try:
                data = os.read(self.fd, 65536)
            except BlockingIOError:
                continue
            except OSError as error:
                raise UIError(f'serial disconnected: {error}') from error
            if not data:
                raise UIError('serial disconnected')
            self.pending += data
            while b'\n' in self.pending:
                raw, self.pending = self.pending.split(b'\n', 1)
                line = raw.rstrip(b'\r').decode('ascii', 'replace')
                self.line_count += 1
                yield line
        raise UIError(f'timed out after {timeout:.1f}s')

    def collect_lines(self, predicate, timeout):
        def done():
            return predicate(self.collected)
        self.collected = []
        self.line_count = 0
        for line in self.lines_until(done, timeout):
            self.collected.append(line)
        return self.collected

    def command(self, command, verb, timeout=4):
        self.write_command(command)
        needle = f'PICASSO_UI {verb} accepted=1'
        lines = self.collect_lines(lambda acc: any(needle in line for line in acc) or
                                 any(f'PICASSO_UI {verb} accepted=0' in line for line in acc), timeout)
        text = '\n'.join(lines)
        if needle not in text:
            raise UIError(f'{verb} was not accepted; last lines: {text[-600:]}')
        return lines

    def tap(self, x, y, hold=60):
        validate_point(x, y)
        if not 1 <= hold <= 2000:
            raise UIError('hold must be 1..2000 ms')
        return self.command(f'tap {x} {y} {hold}', 'tap')

    def swipe(self, x1, y1, x2, y2, ms):
        validate_point(x1, y1)
        validate_point(x2, y2)
        if not 1 <= ms <= 2000:
            raise UIError('swipe duration must be 1..2000 ms')
        return self.command(f'swipe {x1} {y1} {x2} {y2} {ms}', 'swipe')

    def shot_payload(self, scale=3, timeout=30):
        if not 1 <= scale <= 8:
            raise UIError('scale must be 1..8')
        self.write_command(f'shot {scale}')
        state = new_shot_state()

        def scan(line):
            scan_shot_line(line, state)
            if state.get('abort'):
                raise UIError(state['abort'])

        try:
            for line in self.lines_until(lambda: state['ended'] or bool(state['abort']), timeout):
                scan(line)
        except UIError:
            raise
        if not state.get('header') or not state.get('ended'):
            raise UIError('shot did not produce a complete frame')

        # The console mirror is lossy under unrelated kernel logging. Ask the
        # kernel to replay only the missing 360-byte chunks; each replay carries
        # the same frame id and sequence number as the original stream.
        for retry_round in range(4):
            missing = shot_missing(state)
            if not missing:
                break
            if retry_round == 3:
                raise UIError(f'frame still missing {len(missing)} chunks after re-requests')
            for offset, size in missing:
                frame_id = state['header']['id']
                self.write_command(f'shot-part {frame_id} {offset} {size}')
                before = state['pieces'].get(offset)
                answered = False

                def done():
                    return answered or state['rerr'] or bool(state['abort'])

                try:
                    for line in self.lines_until(done, 2.0):
                        scan(line)
                        if state['pieces'].get(offset) is not before:
                            answered = True
                except UIError:
                    # A timeout for one chunk is recovered by the next round;
                    # an in-band abort remains fatal.
                    if state.get('abort'):
                        raise
                state['rerr'] = False
        missing = shot_missing(state)
        if missing:
            raise UIError(f'frame still missing {len(missing)} chunks after re-requests')
        result = assemble_shot(state)
        self.last_shot_source = state.get('source')
        return result

    def shot(self, output, scale=3, timeout=30):
        # A direct-scanout capture can legitimately lose the race with a
        # compositor latch while a transition is animating. Retry that bounded
        # capture-level failure; transport loss is already repaired in place.
        for attempt in range(3):
            try:
                width, height, fmt, payload = self.shot_payload(scale, timeout)
                break
            except UIError as error:
                if attempt == 2 or not ('frame-torn' in str(error) or 'direct-read' in str(error)):
                    raise
        rgb = rgb565le_to_rgb888(payload, width, height)
        write_png(output, width, height, rgb)
        return width, height, len(payload)


def validate_point(x, y):
    if not (0 <= x < WIDTH and 0 <= y < HEIGHT):
        raise UIError(f'point {x},{y} outside {WIDTH}x{HEIGHT}')


def key_positions(count, row):
    # Measured-layout approximation for the corrected 360 pt keyboard at 3x.
    # Rows are centered on 579/621/663/706 pt; the lower-left mode key is at
    # about (22,706) pt, matching the hardware contact reports near (66,2117).
    key_w, gap = 32.0, 4.0
    total = count * key_w + (count - 1) * gap
    first = (360.0 - total) / 2 + key_w / 2
    ys = [579.0, 621.0, 663.0, 706.0]
    return [(round((first + i * (key_w + gap)) * 3), round(ys[row] * 3)) for i in range(count)]


def build_keyboard():
    keys = {}
    rows = [
        ('letters0', 'qwertyuiop', key_positions(10, 0)),
        ('letters1', 'asdfghjkl', key_positions(9, 1)),
        ('letters2', 'zxcvbnm', key_positions(7, 2)),
        ('numbers0', '1234567890', key_positions(10, 0)),
        ('numbers1', '-/:;()$&@', key_positions(9, 1)),
        ('numbers2', '.,?!\'', key_positions(5, 2)),
        ('symbols0', '[]{}#%^*+=', key_positions(10, 0)),
        ('symbols1', '_\\|~<>€£¥', key_positions(9, 1)),
        ('symbols2', '.,?!\'', key_positions(5, 2)),
    ]
    layers = {'letters': ('letters0', 'letters1', 'letters2'),
              'numbers': ('numbers0', 'numbers1', 'numbers2'),
              'symbols': ('symbols0', 'symbols1', 'symbols2')}
    for layer, row_names in layers.items():
        for row_name in row_names:
            match = next(item for item in rows if item[0] == row_name)
            for char, pos in zip(match[1], match[2]):
                keys[(layer, char)] = pos
    # Wider edge keys on row 3 and the bottom row. These are deliberately the
    # center of the key target, not a character grid position.
    keys[('letters', 'shift')] = (66, 1989)
    keys[('letters', 'backspace')] = (1014, 1989)
    keys[('numbers', '#+=')] = (66, 1989)
    keys[('numbers', 'backspace')] = (1014, 1989)
    keys[('symbols', '123')] = (66, 1989)
    keys[('symbols', 'backspace')] = (1014, 1989)
    keys[('letters', '123')] = (66, 2118)
    keys[('numbers', 'abc')] = (66, 2118)
    keys[('symbols', 'abc')] = (66, 2118)
    for layer in ('letters', 'numbers', 'symbols'):
        keys[(layer, ' ')] = (540, 2118)
        keys[(layer, '\n')] = (960, 2118)
    return keys


KEYS = build_keyboard()


def key_sequence(text):
    layer = 'letters'
    sequence = []
    for char in text:
        if char == '\b':
            sequence.append(('tap', KEYS[(layer, 'backspace')], 'backspace'))
            continue
        if char == '\n':
            sequence.append(('tap', KEYS[(layer, '\n')], 'return'))
            continue
        wanted_layer = layer
        shifted = False
        if char.isalpha():
            wanted_layer = 'letters'
            shifted = char.isupper()
            char = char.lower()
        elif ('numbers', char) in KEYS:
            wanted_layer = 'numbers'
        elif ('symbols', char) in KEYS:
            wanted_layer = 'symbols'
        elif char == ' ':
            pass
        else:
            raise UIError(f'no iOS keyboard mapping for {char!r}')
        if char == ' ':
            sequence.append(('tap', KEYS[(layer, ' ')], 'space'))
            continue
        if layer != wanted_layer:
            if wanted_layer == 'letters':
                sequence.append(('tap', KEYS[(layer, 'abc')], 'abc'))
            elif wanted_layer == 'numbers':
                sequence.append(('tap', KEYS[(layer, '123')] if layer == 'letters' else KEYS[(layer, '123')], '123'))
            else:
                if layer == 'letters':
                    sequence.append(('tap', KEYS[(layer, '123')], '123'))
                sequence.append(('tap', KEYS[('numbers', '#+=')], '#+='))
            layer = wanted_layer
        if shifted:
            sequence.append(('tap', KEYS[(layer, 'shift')], 'shift'))
        sequence.append(('tap', KEYS[(layer, char)], char))
    return sequence


def type_text(ui, text, delay_ms=130):
    if not text:
        return 0
    count = 0
    for _kind, pos, name in key_sequence(text):
        ui.write_command(f'tap {pos[0]} {pos[1]} 45')
        count += 1
        time.sleep(delay_ms / 1000.0)
    return count


def picasso_default_port():
    import glob
    ports = sorted(glob.glob('/dev/ttyACM*'))
    return ports[0] if ports else '/dev/ttyACM0'


def add_serial_args(parser):
    parser.add_argument('--port', default=None)


def resolve_port(args):
    if getattr(args, 'port', None):
        return args.port
    return picasso_default_port()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('shot')
    add_serial_args(p)
    p.add_argument('output', type=Path)
    p.add_argument('--scale', type=int, default=3)
    p.add_argument('--timeout', type=float, default=30)
    p = sub.add_parser('tap')
    add_serial_args(p)
    p.add_argument('x', type=int)
    p.add_argument('y', type=int)
    p.add_argument('--hold-ms', type=int, default=60)
    p = sub.add_parser('swipe')
    add_serial_args(p)
    p.add_argument('x1', type=int)
    p.add_argument('y1', type=int)
    p.add_argument('x2', type=int)
    p.add_argument('y2', type=int)
    p.add_argument('ms', type=int)
    p = sub.add_parser('type')
    add_serial_args(p)
    p.add_argument('text')
    p.add_argument('--delay-ms', type=int, default=130)
    p = sub.add_parser('wait-change')
    add_serial_args(p)
    p.add_argument('--timeout', type=float, default=30)
    p.add_argument('--scale', type=int, default=4)
    p.add_argument('--save-first', type=Path)
    p.add_argument('--save-last', type=Path)
    args = parser.parse_args(argv)
    try:
        with PicassoUI(resolve_port(args)) as ui:
            if args.cmd == 'shot':
                w, h, size = ui.shot(args.output, args.scale, args.timeout)
                print(f'saved {args.output} {w}x{h} rgb565le {size} bytes{("; " + ui.last_shot_source) if ui.last_shot_source else ""}')
            elif args.cmd == 'tap':
                ui.tap(args.x, args.y, args.hold_ms)
                print(f'tap accepted {args.x},{args.y}')
            elif args.cmd == 'swipe':
                ui.swipe(args.x1, args.y1, args.x2, args.y2, args.ms)
                print('swipe accepted')
            elif args.cmd == 'type':
                count = type_text(ui, args.text, args.delay_ms)
                print(f'typed {len(args.text)} characters using {count} key taps')
            elif args.cmd == 'wait-change':
                w, h, fmt, first = ui.shot_payload(args.scale, 30)
                first_hash = crc32(first)
                if args.save_first:
                    write_png(args.save_first, w, h, rgb565le_to_rgb888(first, w, h))
                deadline = time.monotonic() + args.timeout
                while time.monotonic() < deadline:
                    w, h, fmt, current = ui.shot_payload(args.scale, 30)
                    if crc32(current) != first_hash:
                        if args.save_last:
                            write_png(args.save_last, w, h, rgb565le_to_rgb888(current, w, h))
                        print('screen changed')
                        return 0
                raise UIError('screen did not change before timeout')
    except (OSError, UIError, ValueError) as error:
        print(f'picasso-ui: error: {error}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
