#!/usr/bin/env python3
"""Correlate Picasso direct-scanout stalls with vsync counters and process CPU.

Device mode owns the CDC serial port, drives realistic back-to-back UI input,
and queues a kernel `ps` sample as soon as a PICASSO_DPU_STALL line leaves the
kernel.  `--self-test` exercises the parsers without a device.
"""
import argparse
import fcntl
import importlib.util
import json
import os
from pathlib import Path
import re
import select
import struct
import sys
import termios
import time

STALL_RE = re.compile(r'PICASSO_DPU_STALL flip=(\d+) gap_us=(\d+) fence_us=(\d+) latch_us=(\d+)(?: vsync_sent=(\d+) vsync_late=(\d+) vsync_maxlate_us=(\d+) vsync_lastlate_us=(\d+))?')
DPU_RE = re.compile(r'PICASSO_DPU_FRAME n=(\d+) period_us=(\d+) fence_us=(\d+) latch_us=(\d+) flips=(\d+)(?: vsync_sent=(\d+) vsync_late=(\d+) vsync_maxlate_us=(\d+) vsync_lastlate_us=(\d+))?')
PS_BEGIN_RE = re.compile(r'PICASSO_PS begin sample=(\d+) total=(\d+) listed=(\d+)')
PS_TOP_RE = re.compile(r'PICASSO_PS top rank=(\d+) pid=(\d+) stat=(\d+) u=(\d+) s=(\d+) r=(\d+) name=(.*)')
PS_NAMED_RE = re.compile(r'PICASSO_PS named name=(.*?) pid=(\d+) u=(\d+) s=(\d+) r=(\d+)')
PS_END_RE = re.compile(r'PICASSO_PS end sample=(\d+)')
UI_ACCEPT_RE = re.compile(r'PICASSO_UI (tap|swipe) accepted=(\d+)')
UI_COMPLETE_RE = re.compile(r'PICASSO_HID ui (tap|swipe) complete reports=(\d+) result=([0-9a-fx]+)')
FRAME_TRACE_RE = re.compile(r'PICASSO_FRAME n=(\d+) offer_ns=(\d+) done_ns=(\d+) svc_us=(\d+) gap_us=(\d+) take_us=(\d+) comp_us=(\d+) hand_us=(\d+)')


def configure_serial(fd):
    attrs = termios.tcgetattr(fd)
    attrs[0] = attrs[1] = attrs[3] = 0
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[4] = attrs[5] = termios.B115200
    attrs[6][termios.VMIN] = attrs[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack('I', termios.TIOCM_DTR | termios.TIOCM_RTS))


def parse_lines(lines):
    """Parse captured lines into stalls, ps samples, input and frame traces."""
    out = {'stalls': [], 'ps_samples': {}, 'ps_order': [], 'dpu': [], 'ui': [], 'frames': []}
    current = None
    for index, line in enumerate(lines, 1):
        if m := STALL_RE.search(line):
            keys = ('flip', 'gap_us', 'fence_us', 'latch_us', 'vsync_sent', 'vsync_late', 'vsync_maxlate_us', 'vsync_lastlate_us')
            row = {k: (int(v) if v is not None else None) for k, v in zip(keys, m.groups())}
            row['line'] = index
            out['stalls'].append(row)
        if m := DPU_RE.search(line):
            keys = ('n', 'period_us', 'fence_us', 'latch_us', 'flips', 'vsync_sent', 'vsync_late', 'vsync_maxlate_us', 'vsync_lastlate_us')
            row = {k: (int(v) if v is not None else None) for k, v in zip(keys, m.groups())}
            row['line'] = index
            out['dpu'].append(row)
        if m := PS_BEGIN_RE.search(line):
            current = {'sample': int(m.group(1)), 'rows': {}, 'line': index}
            out['ps_samples'][current['sample']] = current
            out['ps_order'].append(current['sample'])
        elif current and (m := PS_TOP_RE.search(line)):
            current['rows'][m.group(7).strip()] = {'pid': int(m.group(2)), 'user_ms': int(m.group(4)), 'system_ms': int(m.group(5)), 'resident': int(m.group(6)), 'rank': int(m.group(1))}
        elif current and (m := PS_NAMED_RE.search(line)):
            current['rows'][m.group(1)] = {'pid': int(m.group(2)), 'user_ms': int(m.group(3)), 'system_ms': int(m.group(4)), 'resident': int(m.group(5)), 'rank': None}
        elif current and PS_END_RE.search(line):
            current = None
        if m := UI_ACCEPT_RE.search(line):
            out['ui'].append({'line': index, 'kind': m.group(1), 'accepted': int(m.group(2))})
        if m := UI_COMPLETE_RE.search(line):
            out['ui'].append({'line': index, 'kind': m.group(1), 'complete': True, 'reports': int(m.group(2)), 'result': m.group(3)})
        if m := FRAME_TRACE_RE.search(line):
            keys = ('n', 'offer_ns', 'done_ns', 'svc_us', 'gap_us', 'take_us', 'comp_us', 'hand_us')
            row = {k: int(v) for k, v in zip(keys, m.groups())}
            row['line'] = index
            out['frames'].append(row)
    return out


def cpu_deltas(parsed):
    """Return per-process CPU ms deltas between consecutive PICASSO_PS samples."""
    deltas = []
    order = parsed['ps_order']
    for old_id, new_id in zip(order, order[1:]):
        old, new = parsed['ps_samples'][old_id], parsed['ps_samples'][new_id]
        rows = {}
        for name, nrow in new['rows'].items():
            orow = old['rows'].get(name)
            if not orow or orow['pid'] != nrow['pid']:
                continue
            rows[name] = {
                'pid': nrow['pid'],
                'user_ms': nrow['user_ms'] - orow['user_ms'],
                'system_ms': nrow['system_ms'] - orow['system_ms'],
                'total_ms': nrow['user_ms'] + nrow['system_ms'] - orow['user_ms'] - orow['system_ms'],
            }
        deltas.append({'from': old_id, 'to': new_id, 'rows': rows})
    return deltas


def summarize(parsed):
    stalls = parsed['stalls']
    gaps = [s['gap_us'] for s in stalls]
    late_deltas = []
    for prev, cur in zip(stalls, stalls[1:]):
        if prev.get('vsync_late') is not None and cur.get('vsync_late') is not None:
            late_deltas.append(cur['vsync_late'] - prev['vsync_late'])
    hot = []
    for delta in cpu_deltas(parsed):
        rows = sorted(delta['rows'].values(), key=lambda r: r['total_ms'], reverse=True)[:8]
        hot.append({'from': delta['from'], 'to': delta['to'], 'top': rows})
    return {
        'stall_count': len(stalls),
        'gap_us_min': min(gaps) if gaps else 0,
        'gap_us_max': max(gaps) if gaps else 0,
        'gap_us_mean': sum(gaps) // len(gaps) if gaps else 0,
        'stalls': stalls,
        'vsync_late_deltas_between_stalls': late_deltas,
        'ps_deltas': hot,
        'frame_trace_count': len(parsed['frames']),
    }


class Hunt:
    def __init__(self, args):
        self.args = args
        self.fd = os.open(args.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        configure_serial(self.fd)
        self.pending = b''
        self.lines = []
        self.stall_ps = 0
        self.next_periodic_ps = time.monotonic() + 2
        self.next_input = time.monotonic() + args.input_delay
        self.input_index = 0
        self.active_until = 0

    def write(self, command):
        data = (command + '\r\n').encode('ascii')
        view = memoryview(data)
        while view:
            try:
                n = os.write(self.fd, view)
            except BlockingIOError:
                select.select([], [self.fd], [], 0.2)
                continue
            if n <= 0:
                raise RuntimeError('serial write returned zero')
            view = view[n:]

    def input_command(self):
        # Continuous realistic work: alternating home page swipes and a long
        # Settings-like vertical scroll.  The kernel acknowledgement-paces the
        # actual digitizer reports; host timing only decides when work is queued.
        gestures = [
            'swipe 900 1200 180 1200 320',
            'swipe 180 1200 900 1200 320',
            'swipe 540 1850 540 700 420',
            'swipe 540 700 540 1850 420',
        ]
        cmd = gestures[self.input_index % len(gestures)]
        self.input_index += 1
        return cmd, int(cmd.rsplit(' ', 1)[1]) / 1000.0

    def line(self, line, log):
        self.lines.append(line)
        log.write(line + '\n')
        log.flush()
        if STALL_RE.search(line):
            self.stall_ps += 1
            try:
                self.write('ps')
            except OSError as error:
                print(f'warning: stall ps write failed: {error}', file=sys.stderr)
        if UI_COMPLETE_RE.search(line):
            self.active_until = 0

    def run(self):
        end = time.monotonic() + self.args.seconds
        with open(self.args.out, 'w', buffering=1) as log:
            while time.monotonic() < end:
                now = time.monotonic()
                if not self.args.no_input and now >= self.next_input and now >= self.active_until:
                    cmd, duration = self.input_command()
                    self.write(cmd)
                    self.active_until = now + duration + 0.04
                    self.next_input = now + duration + 0.04
                if now >= self.next_periodic_ps:
                    self.write('ps')
                    self.next_periodic_ps = now + self.args.ps_interval
                ready, _, _ = select.select([self.fd], [], [], 0.05)
                if not ready:
                    continue
                try:
                    data = os.read(self.fd, 65536)
                except BlockingIOError:
                    continue
                if not data:
                    raise RuntimeError('serial disconnected')
                self.pending += data
                while b'\n' in self.pending:
                    raw, self.pending = self.pending.split(b'\n', 1)
                    self.line(raw.rstrip(b'\r').decode('ascii', 'replace'), log)
        os.close(self.fd)
        parsed = parse_lines(self.lines)
        summary = summarize(parsed)
        summary['out'] = str(self.args.out)
        summary['seconds'] = self.args.seconds
        text = json.dumps(summary, indent=2)
        if self.args.summary:
            Path(self.args.summary).write_text(text + '\n')
        print(text)
        return 0 if parsed['stalls'] or self.args.allow_zero_stalls else 2


def self_test():
    fixture = [
        'PICASSO_DPU_STALL flip=80 gap_us=52218 fence_us=0 latch_us=3515 vsync_sent=1000 vsync_late=20 vsync_maxlate_us=60000 vsync_lastlate_us=51000',
        'PICASSO_PS begin sample=1 total=90 listed=90',
        'PICASSO_PS top rank=1 pid=356 stat=1 u=1000 s=2000 r=100 name=aggregated',
        'PICASSO_PS named name=SpringBoard pid=27 u=500 s=700 r=200',
        'PICASSO_PS end sample=1',
        'PICASSO_PS begin sample=2 total=90 listed=90',
        'PICASSO_PS top rank=1 pid=356 stat=1 u=1050 s=2040 r=100 name=aggregated',
        'PICASSO_PS named name=SpringBoard pid=27 u=510 s=710 r=200',
        'PICASSO_PS end sample=2',
        'PICASSO_FRAME n=1 offer_ns=10 done_ns=20 svc_us=30 gap_us=40 take_us=50 comp_us=60 hand_us=70',
    ]
    parsed = parse_lines(fixture)
    assert len(parsed['stalls']) == 1 and parsed['stalls'][0]['vsync_lastlate_us'] == 51000
    deltas = cpu_deltas(parsed)
    assert deltas[0]['rows']['aggregated']['total_ms'] == 90
    assert deltas[0]['rows']['SpringBoard']['total_ms'] == 20
    summary = summarize(parsed)
    assert summary['stall_count'] == 1 and summary['frame_trace_count'] == 1
    print('PASS picasso-stall-hunt parser: stall/vsync fields, ps CPU deltas, frame trace')
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--port', default=os.environ.get('HAKIOS_TTY', '/dev/ttyACM0'))
    ap.add_argument('--seconds', type=float, default=65)
    ap.add_argument('--out', type=Path, default=Path('stall-hunt.log'))
    ap.add_argument('--summary', type=Path)
    ap.add_argument('--ps-interval', type=float, default=8)
    ap.add_argument('--input-delay', type=float, default=3)
    ap.add_argument('--no-input', action='store_true')
    ap.add_argument('--allow-zero-stalls', action='store_true')
    ap.add_argument('--self-test', action='store_true')
    args = ap.parse_args()
    if args.self_test:
        return self_test()
    print('NOTE: for frame breakdown use a variant boot image with picasso-frame-trace=1; keep within the 1022-byte boot-args limit', file=sys.stderr)
    return Hunt(args).run()


if __name__ == '__main__':
    raise SystemExit(main())
