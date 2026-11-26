"""Compile the board CE interrupt bridge with a fake distributor and check the GIC wiring."""
from pathlib import Path
import subprocess
import tempfile


root = Path(__file__).resolve().parents[2]
cpu = (root / "drivers/ArmCpu/ArmCpu.cpp").read_text()
wifi = (root / "wifi-ath10k/kernel-full/bsd/dev/picasso-wifi-glue.c").read_text()
assert "armcpu_spi_pending" not in wifi
assert "gic_poll" not in wifi
assert "__atomic_load_n (&gSpi[slot].active, __ATOMIC_ACQUIRE)" in cpu
mask = cpu.index("extern \"C\" IOReturn armcpu_spi_mask")
unmask = cpu.index("extern \"C\" IOReturn armcpu_spi_unmask")
detach = cpu.index("extern \"C\" IOReturn armcpu_spi_detach")
assert "0x180 + 4 * (intid / 32)" in cpu[mask:unmask]
assert "0x100 + 4 * (intid / 32)" in cpu[unmask:detach]
assert "__atomic_store_n (&spi->active, false" in cpu[detach:]
start = wifi.index("extern int armcpu_spi_attach")
bridge = wifi[start:]
fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef int kern_return_t;
#define KERN_SUCCESS 0
#define KERN_INVALID_ARGUMENT 4
#define KERN_RESOURCE_SHORTAGE 6
#define KERN_FAILURE 5
"""
fixture += bridge
fixture += r"""
static void (*board_handler)(void *);
static void *board_context;
static int attach_calls, mask_calls, unmask_calls, detach_calls, attach_error;
static bool attached_edge;
int armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
    uint32_t *readback, uint64_t *router)
{
    assert(intid >= 448 && intid <= 449 && handler && context && readback && router);
    ++attach_calls; attached_edge = edge; board_handler = handler; board_context = context;
    *readback = 3 | (edge ? 4 : 0); *router = 0x101;
    return attach_error;
}
int armcpu_spi_mask(uint32_t intid) { assert(intid >= 448 && intid <= 449); ++mask_calls; return 0; }
int armcpu_spi_unmask(uint32_t intid) { assert(intid >= 448 && intid <= 449); ++unmask_calls; return 0; }
int armcpu_spi_detach(uint32_t intid) { assert(intid >= 448 && intid <= 449); ++detach_calls; return 0; }
uint64_t armcpu_spi_count(uint32_t intid) { assert(intid >= 448 && intid <= 449); return 17; }
static int fired;
static void fire(void *context, uint32_t intid)
{
    assert(context == (void *)0x1234 && intid == 448);
    ++fired;
}
int main(void)
{
    assert(gic_v3_spi_attach(448, false, fire, (void *)0x1234) == KERN_SUCCESS);
    assert(attach_calls == 1 && !attached_edge);
    board_handler(board_context);
    assert(fired == 1 && gic_v3_spi_count(448) == 17);
    assert(gic_v3_spi_attach(448, false, fire, (void *)0x1234) == KERN_RESOURCE_SHORTAGE);
    gic_v3_spi_mask(448);
    gic_v3_spi_unmask(448);
    assert(mask_calls == 1 && unmask_calls == 1);
    gic_v3_spi_detach(448);
    assert(detach_calls == 1);
    attach_error = 22;
    assert(gic_v3_spi_attach(449, true, fire, (void *)0x1234) == KERN_FAILURE);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "ce-irq"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-x", "c", "-", "-o", binary],
                   input=fixture, text=True, check=True)
    subprocess.run([binary], check=True)
print("PASS: level-SPI bridge, mask/unmask/detach plumbing, attach failure cleanup, and no timer-driven CE dispatch")
