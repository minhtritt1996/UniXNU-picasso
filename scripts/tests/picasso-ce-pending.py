"""Compile the Picasso synthetic CE interrupt bridge and check the ath10k DDR gate."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
wifi = (root / "wifi-ath10k/kernel-full/bsd/dev/picasso-wifi-glue.c").read_text()
patch = (root / "wifi-ath10k/wifi/lx/ath10k/patches/icnss-bootstrap.patch").read_text()
assert "armcpu_spi_attach" not in wifi
assert "ath10k_snoc_ce_ring_advanced" in patch
assert patch.index("!ath10k_snoc_ce_ring_advanced") < patch.index("ath10k_ce_disable_interrupt(ar, ce_id)", patch.index("ath10k_snoc_ce_ring_advanced"))
assert "READ_ONCE(ce->vaddr_rri[ce_id])" in patch
assert "CE_DDR_RRI_MASK" in patch and "CE_DDR_DRRI_SHIFT" in patch
start = wifi.index("#define GIC_POLL_SLOTS")
end = wifi.index("hakios_get_laa_mac", start) if "hakios_get_laa_mac" in wifi[start:] else len(wifi)
bridge = wifi[start:end]
fixture = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef int kern_return_t;
typedef void *thread_t;
typedef int wait_result_t;
#define KERN_SUCCESS 0
#define KERN_INVALID_ARGUMENT 4
#define KERN_RESOURCE_SHORTAGE 6
#define KERN_FAILURE 5
#define THREAD_NULL 0
#define NSEC_PER_USEC 1000
#define __unused
static int thread_starts, thread_names, thread_deallocations, delays;
static kern_return_t kernel_thread_start(void (*entry)(void *, wait_result_t), void *argument, thread_t *out)
{
    assert(entry && !argument && out);
    ++thread_starts;
    *out = (thread_t)(uintptr_t)1;
    return KERN_SUCCESS;
}
static void thread_set_thread_name(thread_t thread, const char *name) { assert(thread); assert(name); ++thread_names; }
static void thread_deallocate(thread_t thread) { assert(thread); ++thread_deallocations; }
static void delay_for_interval(uint32_t interval, uint32_t scale) { assert(interval == 1000 && scale == NSEC_PER_USEC); ++delays; }
'''
fixture += bridge
fixture += r'''
static int fired_context, fired_intid;
static void handler(void *context, uint32_t intid)
{
    fired_context += context == (void *)0x1234;
    fired_intid += intid == 448;
}
int main(void)
{
    assert(gic_v3_spi_attach(448, false, handler, (void *)0x1234) == KERN_SUCCESS);
    assert(thread_starts == 1 && thread_names == 1 && thread_deallocations == 1);
    assert(gic_v3_spi_count(448) == 0);
    struct gic_poll_slot *slot = gic_poll_find(448);
    assert(slot && slot->enabled && slot->handler == handler);
    slot->handler(slot->context, slot->intid);
    assert(fired_context == 1 && fired_intid == 1);
    gic_v3_spi_mask(448);
    assert(!slot->enabled);
    gic_v3_spi_unmask(448);
    assert(slot->enabled);
    gic_v3_spi_detach(448);
    assert(!slot->enabled && !slot->handler && slot->intid == 0);
    assert(gic_v3_spi_count(448) == 0);
    assert(gic_v3_spi_attach(448, false, handler, (void *)0x1234) == KERN_SUCCESS);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "ce-irq"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-x", "c", "-", "-o", binary],
                   input=fixture, text=True, check=True)
    subprocess.run([binary], check=True)
print("PASS: synthetic CE bridge and ath10k DDR ring-advance gate are present")
