#!/usr/bin/env python3
"""Compile and run the Apple80211 record-layout host fixture.

The fixture includes the same sys/hakios.apple80211.h the kernel shim compiles
and pins the iOS 16 arm64 sizes, offsets and channel arithmetic.  A pass means
the shared header is self-contained and the pinned ABI still holds on a host
compiler; it says nothing about the on-device IO80211.framework, whose side of
the ABI was read out of iOS 16.5.
"""
import argparse
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / 'scripts/tests/picasso-apple80211-layout-host.c'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)

    compiler = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
    if compiler is None:
        raise RuntimeError('No C compiler available')
    exe = out / 'picasso-apple80211-layout-host'
    result = subprocess.run(
        [compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1',
         str(FIXTURE), '-o', str(exe)],
        capture_output=True, text=True)
    (out / 'apple80211-layout-compile.log').write_text(result.stdout + result.stderr)
    if result.returncode != 0:
        raise SystemExit('compile failed; see apple80211-layout-compile.log')
    result = subprocess.run([str(exe)], capture_output=True, text=True)
    (out / 'apple80211-layout-run.log').write_text(result.stdout + result.stderr)
    print(result.stdout.strip() or result.stderr.strip())
    raise SystemExit(result.returncode)


if __name__ == '__main__':
    main()
