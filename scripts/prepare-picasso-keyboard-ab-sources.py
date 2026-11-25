#!/usr/bin/env python3
"""Stage matched keyboard A/B sources. Does not build, sign, or install anything."""
import argparse
import hashlib
import json
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / 'package/picasso-springboard'
KEYBOARD = 'picasso-keyboard-size.m'
FILES = (
    'picasso-springboard-probe.m',
    'picasso-astc-guard.m',
    'picasso-astc-guard-core.h',
    'picasso-statusbar-metrics.m',
    KEYBOARD,
    'picasso-input-cache.m',
)
APPLY = b'    result.width = 360;\n    picasso_keyboard_note("applied_320_to_360");'
CONTROL = b'    picasso_keyboard_note("control_keep_320");'


def stage(destination):
    output = destination.resolve()
    if output.is_relative_to(SOURCE) or any((SOURCE / name).is_symlink() for name in FILES):
        raise ValueError('Require separate output and real source files')
    inputs = {name: (SOURCE / name).read_bytes() for name in FILES}
    if inputs[KEYBOARD].count(APPLY) != 1 or CONTROL in inputs[KEYBOARD]:
        raise ValueError('Keyboard geometry edit no longer matches the reviewed source')
    variants = {'A': dict(inputs), 'B': inputs}
    variants['A'][KEYBOARD] = inputs[KEYBOARD].replace(APPLY, CONTROL)
    output.mkdir(mode=0o700, exist_ok=False)
    hashes = {}
    for label, files in variants.items():
        directory = output / label
        directory.mkdir()
        hashes[label] = {}
        for name, data in files.items():
            (directory / name).write_bytes(data)
            hashes[label][name] = hashlib.sha256(data).hexdigest()
    report = {
        'schema': 'picasso-keyboard-ab-sources-v1',
        'hardware_tested': False,
        'sha256': hashes,
        'entry': 'picasso-springboard-probe.m',
        'only_changed_source': KEYBOARD,
    }
    (output / 'manifest.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    print(f'Staged A (preserve stock width) and B (apply fix) in {output}; source inputs only')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True, help='new directory under an existing parent')
    args = parser.parse_args()
    try:
        stage(args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
