"""Exercise the board poller against a simulated, read-only GIC distributor."""
from pathlib import Path
import subprocess
import tempfile


root = Path(__file__).resolve().parents[2]
cpu = (root / "drivers/ArmCpu/ArmCpu.cpp").read_text()
wifi = (root / "wifi-ath10k/kernel-full/bsd/dev/picasso-wifi-glue.c").read_text()
start = cpu.index('extern "C" bool armcpu_spi_pending')
pending = cpu[start:cpu.index("\n}", start) + 2]
poll = wifi[wifi.index("#define GIC_POLL_SLOTS"):wifi.index("static void\ngic_poll_runs")]
fixture = r"""
#include <cassert>
#include <cstdint>
#include <cstddef>
using thread_t = void *;
static unsigned words[32], reads, calls;
static uintptr_t gDist = 1;
static bool armcpu_gic_ready = true, radio_ready = true;
static bool hakios_wifi_icnss_ready() { return radio_ready; }
static unsigned read32(uintptr_t base, unsigned offset) {
    assert(base == gDist && offset >= 0x200 && offset < 0x280 && !(offset % 4));
    ++reads;
    return words[(offset - 0x200) / 4];
}
"""
fixture += pending + "\n" + poll
fixture += r"""
static void fire(void *, uint32_t id) { assert(id == 448); ++calls; }
int main() {
    for (unsigned i = 0; i < 12; ++i)
        gic_poll_slots[i] = {446+i, fire, nullptr, true, 0};
    gic_poll_once();
    assert(!calls && reads == 12);
    words[14] = 1;
    radio_ready = false;
    gic_poll_once();
    assert(!calls && reads == 12);
    radio_ready = true;
    gic_poll_slots[2].enabled = false;
    gic_poll_once();
    assert(!calls);
    gic_poll_slots[2].enabled = true;
    gic_poll_once();
    assert(calls == 1 && gic_poll_slots[2].count == 1);
    words[14] = 0;
    gic_poll_once();
    assert(calls == 1);
    unsigned before = reads;
    assert(!armcpu_spi_pending(31) && !armcpu_spi_pending(1020));
    armcpu_gic_ready = false;
    assert(!armcpu_spi_pending(448) && reads == before);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "pending"
    subprocess.run(["c++", "-std=c++17", "-x", "c++", "-", "-o", binary],
                   input=fixture, text=True, check=True)
    subprocess.run([binary], check=True)
print("PASS: silent distributor, masked vectors, radio down, GIC bank boundary, real pending level")
