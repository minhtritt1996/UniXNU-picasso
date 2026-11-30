#!/usr/bin/env python3
"""Build a RAM-boot test image from a known-good release boot image.

The payload is always extracted from the selected base image first.  This avoids
splicing a new kernel into a stale payload left behind by another experiment.
"""

import argparse
import hashlib
import json
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

BOOT_MAGIC = b"ANDROID!"
KERNEL_PATH = "::/EFI/UniXNU/Payloads/kernel.macho"
CONFIG_PATH = "::/EFI/UniXNU/unixnu.toml"
GPUADDON_PATH = "::/EFI/UniXNU/Payloads/kernel.macho.gpuaddon"
TRUSTCACHE_PATH = "::/EFI/UniXNU/Payloads/kernel.macho.trustcache"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def boot_layout(path):
    data = path.read_bytes()
    if data[:8] != BOOT_MAGIC:
        raise ValueError(f"{path}: not an Android boot image")
    kernel_size, _ka, ramdisk_size, _ra, second_size, _sa, _ta, page, header_version, _osv = struct.unpack_from("<10I", data, 8)
    if header_version != 1:
        raise ValueError(f"{path}: boot image header v{header_version} unsupported")
    dtbo_size, = struct.unpack_from("<I", data, 1632)

    def pages(n):
        return (n + page - 1) // page * page

    k_off = page
    r_off = k_off + pages(kernel_size)
    s_off = r_off + pages(ramdisk_size)
    d_off = s_off + pages(second_size)
    return data, kernel_size, ramdisk_size, second_size, dtbo_size, page, k_off, r_off, s_off, d_off


def image_id(img, kernel_size, ramdisk_size, second_size, dtbo_size, k_off, r_off, s_off, d_off):
    h = hashlib.sha1()
    for off, size in ((k_off, kernel_size), (r_off, ramdisk_size), (s_off, second_size), (d_off, dtbo_size)):
        h.update(bytes(img[off:off + size]))
        h.update(struct.pack("<I", size))
    return h.digest()


def extract_payload(base):
    data, kernel_size, ramdisk_size, second_size, dtbo_size, page, k_off, r_off, s_off, d_off = boot_layout(base)
    stored = bytes(data[576:576 + 20])
    actual = image_id(data, kernel_size, ramdisk_size, second_size, dtbo_size, k_off, r_off, s_off, d_off)
    if stored != actual:
        raise ValueError(f"{base}: image id mismatch; not a known-good intact base image")
    return bytes(data[r_off:r_off + ramdisk_size]), ramdisk_size


def splice(base, payload, output):
    data, kernel_size, ramdisk_size, second_size, dtbo_size, page, k_off, r_off, s_off, d_off = boot_layout(base)
    if len(payload) != ramdisk_size:
        raise ValueError(f"payload size {len(payload)} != base ramdisk size {ramdisk_size}")
    img = bytearray(data)
    img[r_off:r_off + ramdisk_size] = payload
    img[576:576 + 32] = image_id(img, kernel_size, ramdisk_size, second_size, dtbo_size, k_off, r_off, s_off, d_off).ljust(32, b"\0")
    output.write_bytes(img)


def parse_gpuaddon(data):
    if len(data) < 24 or data[:8] != b"NGPUADD2":
        raise ValueError("gpuaddon: not an NGPUADD2 container")
    count, reserved, total = struct.unpack_from("<IIQ", data, 8)
    if reserved or total != len(data) or count > 4096:
        raise ValueError("gpuaddon: invalid container header")
    at = 24
    files = []
    import zlib
    for _ in range(count):
        if len(data) - at < 24:
            raise ValueError("gpuaddon: truncated entry header")
        name_bytes, mode, size, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name_pad = (name_bytes + 7) & ~7
        data_pad = (packed + 7) & ~7
        if name_bytes < 2 or name_bytes > 160 or len(data) - at < name_pad + data_pad:
            raise ValueError("gpuaddon: invalid entry extent")
        raw_name = data[at:at + name_bytes]
        if raw_name[-1:] != b"\0" or b"\0" in raw_name[:-1]:
            raise ValueError("gpuaddon: invalid entry filename")
        at += name_pad
        try:
            payload = zlib.decompress(data[at:at + packed])
        except zlib.error as e:
            raise ValueError(f"gpuaddon: invalid compressed entry {raw_name[:-1]!r}: {e}") from e
        if len(payload) != size:
            raise ValueError(f"gpuaddon: entry {raw_name[:-1]!r} size mismatch")
        at += data_pad
        files.append((raw_name[:-1].decode("utf-8", "replace"), mode, payload))
    if at != len(data):
        raise ValueError("gpuaddon: trailing bytes")
    return files


def macho_cdhash(data, name):
    if len(data) < 32 or struct.unpack_from("<I", data)[0] != 0xfeedfacf:
        return None
    _magic, cpu, _subtype, filetype, commands, command_bytes, _flags, _reserved = struct.unpack_from("<8I", data)
    if cpu != 0x100000c or filetype not in (2, 6, 8):
        return None
    if 32 + command_bytes > len(data):
        raise ValueError(f"gpuaddon:{name}: truncated Mach-O load commands")
    cursor = 32
    signatures = []
    for _ in range(commands):
        if cursor + 8 > 32 + command_bytes:
            raise ValueError(f"gpuaddon:{name}: truncated load command")
        command, size = struct.unpack_from("<II", data, cursor)
        if size < 8 or cursor + size > 32 + command_bytes:
            raise ValueError(f"gpuaddon:{name}: invalid load command size")
        if command == 0x1d:
            if size != 16:
                raise ValueError(f"gpuaddon:{name}: invalid LC_CODE_SIGNATURE size")
            signatures.append(struct.unpack_from("<II", data, cursor + 8))
        cursor += size
    if not signatures:
        return None
    if len(signatures) != 1:
        raise ValueError(f"gpuaddon:{name}: expected one LC_CODE_SIGNATURE")
    offset, length = signatures[0]
    if offset < cursor or length < 12 or offset + length > len(data):
        raise ValueError(f"gpuaddon:{name}: invalid code-signature extent")
    signature = data[offset:offset + length]
    magic, extent, count = struct.unpack_from(">III", signature)
    if magic != 0xfade0cc0 or not 12 + count * 8 <= extent <= length:
        raise ValueError(f"gpuaddon:{name}: invalid code-signature superblob")
    directories = []
    for index in range(count):
        slot, start = struct.unpack_from(">II", signature, 12 + index * 8)
        if start < 12 + count * 8 or start + 8 > extent:
            raise ValueError(f"gpuaddon:{name}: invalid signature blob offset")
        blob_magic, blob_size = struct.unpack_from(">II", signature, start)
        if blob_size < 8 or start + blob_size > extent:
            raise ValueError(f"gpuaddon:{name}: invalid signature blob size")
        if slot == 0:
            if blob_magic != 0xfade0c02 or blob_size < 40:
                raise ValueError(f"gpuaddon:{name}: invalid primary CodeDirectory")
            directories.append(signature[start:start + blob_size])
    if len(directories) != 1:
        raise ValueError(f"gpuaddon:{name}: expected one primary CodeDirectory")
    directory = directories[0]
    _magic, _length, _version, _cd_flags, hash_offset, _ident, special, slots, limit = struct.unpack_from(">9I", directory)
    hash_size, hash_type, _platform, page_shift = struct.unpack_from(">4B", directory, 36)
    page_bytes = 1 << page_shift
    if hash_size != 32 or hash_type != 2:
        raise ValueError(f"gpuaddon:{name}: CodeDirectory is not SHA-256")
    if page_bytes != 4096:
        raise ValueError(f"gpuaddon:{name}: code signature uses {page_bytes}-byte pages, expected 4096")
    if limit > len(data) or slots != (limit + page_bytes - 1) // page_bytes or hash_offset < special * 32 or hash_offset + slots * 32 > len(directory):
        raise ValueError(f"gpuaddon:{name}: invalid CodeDirectory layout")
    return hashlib.sha256(directory).digest()[:20]


def validate_trustcache(trustcache_path: Path, gpuaddon_path: Path | None = None):
    data = trustcache_path.read_bytes()
    if len(data) < 8:
        raise ValueError(f"{trustcache_path}: truncated trustcache bundle")
    count, = struct.unpack_from("<I", data)
    if not 1 <= count <= 32 or len(data) < 4 + count * 4:
        raise ValueError(f"{trustcache_path}: invalid trustcache module count {count}")
    offsets = list(struct.unpack_from("<" + "I" * count, data, 4))
    if offsets[0] != 4 + count * 4 or any(a >= b for a, b in zip(offsets, offsets[1:] + [len(data)])):
        raise ValueError(f"{trustcache_path}: invalid trustcache module offsets {offsets}")
    all_hashes = set()
    for module_index, start in enumerate(offsets):
        end = offsets[module_index + 1] if module_index + 1 < count else len(data)
        if end <= start or start + 24 > end:
            raise ValueError(f"{trustcache_path}: module {module_index} has invalid extent {start}..{end}")
        version, = struct.unpack_from("<I", data, start)
        entries, = struct.unpack_from("<I", data, start + 20)
        expected = 24 + entries * 24
        if version != 2:
            raise ValueError(f"{trustcache_path}: module {module_index} version {version}, expected 2")
        if end - start != expected:
            raise ValueError(f"{trustcache_path}: module {module_index} length {end - start}, expected {expected} for {entries} entries")
        previous = None
        for entry_index in range(entries):
            row = data[start + 24 + entry_index * 24:start + 48 + entry_index * 24]
            cdhash, tail = row[:20], row[20:24]
            hash_type, flags = tail[0], int.from_bytes(tail[1:], "little")
            if previous is not None and cdhash <= previous:
                raise ValueError(f"{trustcache_path}: module {module_index} entry {entry_index} is not strictly sorted")
            if module_index == count - 1:
                if tail != b"\x02\x00\x00\x00":
                    raise ValueError(f"{trustcache_path}: owned module entry {entry_index} has hash_type/flags {tail.hex()}, expected 02000000")
            elif hash_type not in (1, 2):
                raise ValueError(f"{trustcache_path}: module {module_index} entry {entry_index} has invalid hash_type {hash_type}")
            previous = cdhash
            all_hashes.add(cdhash)
    if gpuaddon_path is not None:
        signed = 0
        for name, _mode, payload in parse_gpuaddon(gpuaddon_path.read_bytes()):
            cdhash = macho_cdhash(payload, name)
            if cdhash is None:
                continue
            signed += 1
            if cdhash not in all_hashes:
                raise ValueError(f"{trustcache_path}: gpuaddon:{name} CDHash {cdhash.hex()} is absent from all trustcache modules")
        if signed == 0:
            raise ValueError(f"{gpuaddon_path}: no thin signed arm64 Mach-O files found")


def quote(path):
    return shlex.quote(str(Path(path).resolve()))


def mcopy(repo, container, payload, source, dest):
    if shutil.which("mcopy"):
        subprocess.run(["mcopy", "-o", "-i", str(payload), str(source), dest], check=True)
        return
    cmd = f"cd {quote(repo)} && mcopy -o -i {quote(payload)} {quote(source) if not str(source).startswith('::') else source} {dest if str(dest).startswith('::') else quote(dest)}"
    subprocess.run(["docker", "exec", container, "bash", "-lc", cmd], check=True)


def edit_args(text, set_args, drop_args):
    match = re.search(r'(?m)^args = "([^"]*)"$', text)
    if not match:
        raise ValueError("unixnu.toml has no single-line xnu args = \"...\" entry")
    tokens = match.group(1).split()
    drop_keys = set(drop_args)
    replacements = {}
    for item in set_args:
        if "=" not in item:
            raise ValueError(f"--set-arg must be KEY=VALUE, got {item!r}")
        replacements[item.split("=", 1)[0]] = item
    result = []
    replaced = set()
    for token in tokens:
        key = token.split("=", 1)[0]
        if key in drop_keys or token in drop_keys:
            continue
        if key in replacements:
            result.append(replacements[key])
            replaced.add(key)
        else:
            result.append(token)
    for key, token in replacements.items():
        if key not in replaced:
            result.append(token)
    keys = [token.split("=", 1)[0] for token in result]
    duplicates = sorted({key for key in keys if keys.count(key) > 1})
    if duplicates:
        raise ValueError(f"duplicate boot-arg keys after edit: {', '.join(duplicates)}")
    args = " ".join(result)
    return text[:match.start(1)] + args + text[match.end(1):], args


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path, help="known-good release Android boot image")
    parser.add_argument("--kernel", required=True, type=Path, help="kernel.macho to inject")
    parser.add_argument("--gpuaddon", type=Path, help="optional kernel.macho.gpuaddon to inject")
    parser.add_argument("--trustcache", type=Path, help="optional kernel.macho.trustcache to inject")
    parser.add_argument("--output", required=True, type=Path, help="output boot image")
    parser.add_argument("--set-arg", action="append", default=[], help="set/replace boot arg KEY=VALUE")
    parser.add_argument("--drop-arg", action="append", default=[], help="drop boot arg by key or exact token")
    parser.add_argument("--require-arg", action="append", default=[], help="require exact boot arg token in final config")
    parser.add_argument("--max-args-bytes", type=int, default=1020)
    parser.add_argument("--allow-sheng-vsync", action="store_true", help="allow explicit sheng-vsync override")
    parser.add_argument("--container", default="unixnu-kd439-builder")
    parser.add_argument("--repo", type=Path, default=Path.cwd())
    args = parser.parse_args()

    file_checks = [(args.base, "base"), (args.kernel, "kernel")]
    if args.gpuaddon is not None:
        file_checks.append((args.gpuaddon, "gpuaddon"))
    if args.trustcache is not None:
        file_checks.append((args.trustcache, "trustcache"))
    for path, label in file_checks:
        if not path.is_file():
            raise ValueError(f"missing {label}: {path}")
    if args.trustcache is not None:
        validate_trustcache(args.trustcache, args.gpuaddon)
    args.output.parent.mkdir(parents=True, exist_ok=True)

    payload_bytes, payload_size = extract_payload(args.base)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as td:
        temp = Path(td)
        payload = temp / "payload.img"
        payload.write_bytes(payload_bytes)
        extracted_config = temp / "unixnu.toml"
        mcopy(args.repo, args.container, payload, CONFIG_PATH, extracted_config)
        config_text = extracted_config.read_text()
        config_text, final_args = edit_args(config_text, args.set_arg, args.drop_arg)
        if len(final_args.encode()) > args.max_args_bytes:
            raise ValueError(f"boot args are {len(final_args.encode())} bytes > {args.max_args_bytes}")
        if not args.allow_sheng_vsync and any(token.startswith("sheng-vsync=") for token in final_args.split()):
            raise ValueError("sheng-vsync override is forbidden for release-based images unless --allow-sheng-vsync is used")
        missing = [token for token in args.require_arg if token not in final_args.split()]
        if missing:
            raise ValueError(f"missing required boot args: {' '.join(missing)}")
        edited_config = temp / "unixnu-edited.toml"
        edited_config.write_text(config_text)

        binary_injections = [
            ("kernel", args.kernel, KERNEL_PATH, "kernel.macho", "kernel-roundtrip", "kernel-roundtrip.macho"),
        ]
        if args.gpuaddon is not None:
            binary_injections.append(
                ("gpuaddon", args.gpuaddon, GPUADDON_PATH, "kernel.macho.gpuaddon", "gpuaddon-roundtrip", "gpuaddon-roundtrip")
            )
        if args.trustcache is not None:
            binary_injections.append(
                ("trustcache", args.trustcache, TRUSTCACHE_PATH, "kernel.macho.trustcache", "trustcache-roundtrip", "trustcache-roundtrip")
            )

        mcopy(args.repo, args.container, payload, edited_config, CONFIG_PATH)
        for _key, src_path, fat_path, _label, _check, _rt_name in binary_injections:
            mcopy(args.repo, args.container, payload, src_path, fat_path)

        roundtrip_config = temp / "unixnu-roundtrip.toml"
        mcopy(args.repo, args.container, payload, CONFIG_PATH, roundtrip_config)
        if roundtrip_config.read_bytes() != edited_config.read_bytes():
            raise ValueError("round-trip verification failed: unixnu.toml in payload differs")
        for _key, src_path, fat_path, label, _check, rt_name in binary_injections:
            rt_path = temp / rt_name
            mcopy(args.repo, args.container, payload, fat_path, rt_path)
            if sha256(rt_path) != sha256(src_path):
                raise ValueError(f"round-trip verification failed: {label} in payload differs")

        final_payload = args.output.parent / (args.output.stem + ".payload.img")
        shutil.copyfile(payload, final_payload)
        splice(args.base, payload.read_bytes(), args.output)

    manifest = {
        "base": str(args.base), "base_sha256": sha256(args.base),
        "kernel": str(args.kernel), "kernel_sha256": sha256(args.kernel),
        "payload": str(final_payload), "payload_sha256": sha256(final_payload),
        "output": str(args.output), "output_sha256": sha256(args.output),
        "args": final_args,
        "payload_provenance": "extracted-from-base-image",
        "checks": [
            "base-image-id", "payload-extracted-from-base", "args-length", "no-duplicate-args",
            "sheng-vsync-policy", "config-roundtrip",
            *[check for _key, _src, _fat, _lbl, check, _rt in binary_injections],
            *(["trustcache-semantic"] if args.trustcache is not None else []),
            "boot-image-id-recomputed",
        ],
    }
    for key, src_path, _fat, _lbl, _check, _rt in binary_injections[1:]:
        manifest[key] = str(src_path)
        manifest[f"{key}_sha256"] = sha256(src_path)
    manifest_path = args.output.parent / (args.output.name + ".manifest.json")
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps({k: manifest[k] for k in ("output", "output_sha256", "payload_sha256", "args")}, indent=2))
    print(f"manifest={manifest_path}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        sys.exit(1)
