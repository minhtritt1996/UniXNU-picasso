"""Exercise the actual first-record writer; the sink accepts just one drain."""
from pathlib import Path
import argparse
import subprocess
import tempfile


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path, help="prepared XNU bsd/dev/picasso_usb.c")
source = parser.parse_args().source.read_text()


def helper(name):
    start = source.index("static void\n" + name + "(")
    return source[start:source.index("\n}", start) + 2]


fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static char pending[4096], delivered[4096];
static unsigned n, drains;
static void pup_put(char c) { assert(n < sizeof(pending) - 1); pending[n++] = c; }
static void pup_puts(const char *s, int count) { while (count--) pup_put(*s++); }
static void picasso_usb_panic_flush(void) {
    if (drains++ == 0) memcpy(delivered, pending, n);
}
"""
fixture += helper("pup_queue_hex64") + "\n" + helper("pup_panic_header")
fixture += r"""
int main(void) {
    pup_panic_header(UINT64_C(0xfedcba9876543210), 0, UINT32_C(0xbe000411),
        UINT64_C(0x123456789), UINT64_MAX, UINT32_MAX, 7, false, 0);
    assert(drains == 1);
    assert(strcmp(delivered,
        "PICASSO PANIC caller=0xfedcba9876543210 ELR_EL1=0x0000000000000000"
        " ESR_EL1=0x00000000be000411 FAR_EL1=0x0000000123456789"
        " thread=0xffffffffffffffff reason=0x00000000ffffffff"
        " wifi_down=0x0000000000000007\r\n") == 0);
    printf("PASS: %u header bytes, one drain; no truncated field or NUL\n", n);
    n = drains = 0;
    memset(delivered, 0, sizeof(delivered));
    pup_panic_header(0, 1, UINT32_C(0xbe000411), 2, 3, 0, 7, true, UINT64_MAX);
    assert(drains == 1 && strcmp(delivered,
        "PICASSO SERROR saved_lr=0xffffffffffffffff saved_pc=0x0000000000000001"
        " ESR_EL1=0x00000000be000411 FAR_EL1=0x0000000000000002"
        " thread=0x0000000000000003 reason=0x0000000000000000"
        " wifi_down=0x0000000000000007\r\n") == 0);
    printf("PASS: %u saved SError bytes, one drain\n", n);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / "check-first-record"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-xc", "-", "-o", test],
                   input=fixture, text=True, check=True)
    subprocess.run([test], check=True)
