#!/usr/bin/env python3
"""Compile and run the scan-cache host fixture."""
import argparse
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / 'scripts/tests/picasso-scan-cache-host.c'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)

    compiler = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
    if compiler is None:
        raise RuntimeError('No C compiler available')
    exe = out / 'picasso-scan-cache-host'
    result = subprocess.run(
        [compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1',
         '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
         str(FIXTURE), '-o', str(exe)],
        capture_output=True, text=True)
    (out / 'scan-cache-compile.log').write_text(result.stdout + result.stderr)
    if result.returncode != 0:
        raise SystemExit('compile failed; see scan-cache-compile.log')
    result = subprocess.run([str(exe)], capture_output=True, text=True)
    (out / 'scan-cache-run.log').write_text(result.stdout + result.stderr)
    print(result.stdout.strip() or result.stderr.strip())
    raise SystemExit(result.returncode)


if __name__ == '__main__':
    main()
