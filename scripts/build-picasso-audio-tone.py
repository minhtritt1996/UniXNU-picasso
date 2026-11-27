#!/usr/bin/env python3
"""Build the signed AudioQueue speaker-validation helper and integrate it into an addon/trustcache pair."""
from pathlib import Path
import argparse, hashlib, inspect, json, os, shutil, struct, subprocess, sys
ROOT = Path(__file__).resolve().parents[1]

def sha(data): return hashlib.sha256(data).hexdigest()
def executable_identity(data):
    sys.path.insert(0, str(ROOT / 'scripts'))
    from picasso_ui_trust import library_identity
    body = inspect.getsource(library_identity).replace('kind != 6', 'kind != 2')
    ns = dict(library_identity.__globals__)
    exec(body, ns)
    result = ns['library_identity'](data)
    if result['code_page_bytes'] != 4096: raise ValueError('Require native 4K signature slots')
    return result

def load_addon_module():
    import importlib.util
    spec = importlib.util.spec_from_file_location('addgpu', ROOT / 'scripts/add-gpu-addon-file.py')
    module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
    return module

def extend_trustcache(base, cdhash):
    data = bytearray(base)
    count = struct.unpack_from('<I', data)[0]
    offsets = list(struct.unpack_from('<' + 'I' * count, data, 4))
    if count != 3: raise ValueError('Expected the existing three-module Picasso trustcache')
    start = offsets[2]
    version, uuid, entries_count = struct.unpack_from('<I16sI', data, start)
    entries = [bytes(data[start + 24 + i * 24:start + 24 + (i + 1) * 24]) for i in range(entries_count)]
    entry = bytes.fromhex(cdhash) + bytes([2, 0, 0, 0])
    if entry not in entries: entries.append(entry)
    entries.sort(key=lambda item: item[:20])
    module = struct.pack('<I16sI', version, uuid, len(entries)) + b''.join(entries)
    return bytes(data[:start]) + module

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--base-addon', type=Path, required=True)
    parser.add_argument('--base-trustcache', type=Path, required=True)
    parser.add_argument('--direct', action='store_true', help='build the direct PicassoAudio playback/capture validation helper')
    args = parser.parse_args()
    out = args.output.resolve(); out.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ.get('PICASSO_AUDIO_SDK', str(Path.home() / 'theos/sdks/iPhoneOS16.5.sdk')))
    cc = os.environ.get('PICASSO_AUDIO_CC') or shutil.which('clang-18')
    ld = os.environ.get('PICASSO_AUDIO_LD') or shutil.which('ld64.lld-18')
    if not sdk.is_dir() or not cc or not ld: raise ValueError('Missing iPhoneOS SDK or clang/ld64.lld 18')
    source = ROOT / ('scripts/tests/picasso-tone-direct-ios.c' if args.direct else 'scripts/tests/picasso-tone-ios.c')
    frameworks = ['IOKit', 'CoreFoundation'] if args.direct else ['AudioToolbox', 'CoreFoundation']
    obj = out / 'picasso-tone.o'; binary = out / 'picasso-tone'
    commands = [
        [cc, '-target', 'arm64-apple-ios16.0', '-isysroot', str(sdk), '-O2', '-Wall', '-Wextra', '-Werror', '-c', str(source), '-o', str(obj)],
        [ld, '-arch', 'arm64', '-platform_version', 'ios', '16.0', '16.5', '-execute', '-syslibroot', str(sdk), '-lSystem', *(item for framework in frameworks for item in ('-framework', framework)), str(obj), '-o', str(binary), '-adhoc_codesign'],
    ]
    for index, command in enumerate(commands):
        run = subprocess.run(command, capture_output=True, text=True)
        (out / f'build-{index}.log').write_text(run.stdout + run.stderr)
        if run.returncode: raise RuntimeError(run.stdout + run.stderr)
    data = binary.read_bytes(); identity = executable_identity(data)
    addon_module = load_addon_module()
    files = addon_module.parse(args.base_addon.read_bytes())
    files = [item for item in files if item[0] != 'audio-tools/picasso-tone']
    files.append(('audio-tools/picasso-tone', 0o755, data))
    addon = addon_module.build(files)
    trustcache = extend_trustcache(args.base_trustcache.read_bytes(), identity['cdhash'])
    (out / 'kernel.macho.gpuaddon').write_bytes(addon)
    (out / 'kernel.macho.trustcache').write_bytes(trustcache)
    report = dict(passed=True, identity=identity, entries=len(files), addon_sha256=sha(addon), trustcache_sha256=sha(trustcache), commands=commands)
    (out / 'build-report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({key: report[key] for key in ('passed', 'identity', 'entries', 'addon_sha256', 'trustcache_sha256')}))
if __name__ == '__main__': main()
