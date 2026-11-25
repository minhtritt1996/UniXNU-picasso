#!/usr/bin/env python3
"""Replace one CDHash in the owned module of a payload trust-cache bundle.

  picasso-swap-trust-cdhash.py BUNDLE OLD_LIBRARY NEW_LIBRARY OUTPUT

The bundle is <count:u32><offsets:u32...> followed by TrustCache v2 modules.
Only the last (owned) module may change: the entry carrying OLD_LIBRARY's
CDHash is rewritten to NEW_LIBRARY's CDHash and the module stays sorted.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from picasso_ui_trust import library_identity  # noqa: E402


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    bundle = bytearray(Path(sys.argv[1]).read_bytes())
    old = bytes.fromhex(library_identity(Path(sys.argv[2]).read_bytes())['cdhash'])
    new_identity = library_identity(Path(sys.argv[3]).read_bytes())
    if new_identity['code_page_bytes'] != 4096:
        raise SystemExit('new library must use 4 KiB code slots')
    new = bytes.fromhex(new_identity['cdhash'])
    count, = struct.unpack_from('<I', bundle)
    offsets = struct.unpack_from(f'<{count}I', bundle, 4)
    start, end = offsets[-1], len(bundle)
    version, = struct.unpack_from('<I', bundle, start)
    entries, = struct.unpack_from('<I', bundle, start + 20)
    if version != 2 or start + 24 + entries * 24 != end:
        raise SystemExit('owned module is not a TrustCache v2 module')
    rows = [bytes(bundle[start + 24 + i * 24:start + 48 + i * 24]) for i in range(entries)]
    hits = [i for i, row in enumerate(rows) if row[:20] == old]
    if len(hits) != 1 or any(row[:20] == new for row in rows):
        raise SystemExit(f'expected one old entry and no new entry, found {len(hits)}')
    for module in range(count - 1):
        if old in bundle[offsets[module]:offsets[module + 1]]:
            raise SystemExit('old CDHash also appears in an original module')
    rows[hits[0]] = new + rows[hits[0]][20:]
    rows.sort(key=lambda row: row[:20])
    bundle[start + 24:end] = b''.join(rows)
    Path(sys.argv[4]).write_bytes(bundle)
    print(f'replaced {old.hex()} -> {new.hex()} in module {count - 1} ({entries} entries)')


if __name__ == '__main__':
    main()
