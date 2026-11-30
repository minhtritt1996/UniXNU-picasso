"""Compile the Picasso CE interrupt bridge and check the ath10k DDR gate."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
wifi = (root / "wifi-ath10k/kernel-full/bsd/dev/picasso-wifi-glue.c").read_text()
patch = (root / "wifi-ath10k/wifi/lx/ath10k/patches/icnss-bootstrap.patch").read_text()
assert "armcpu_spi_attach" in wifi
assert "TIMEOUT_URGENCY_SYS_CRITICAL" in wifi
assert "assert_wait_deadline_with_leeway" in wifi
assert "ath10k_snoc_ce_ring_advanced" in patch
assert patch.index("!ath10k_snoc_ce_ring_advanced") < patch.index("ath10k_ce_disable_interrupt(ar, ce_id)", patch.index("ath10k_snoc_ce_ring_advanced"))
assert "READ_ONCE(ce->vaddr_rri[ce_id])" in patch
assert "CE_DDR_RRI_MASK" in patch and "CE_DDR_DRRI_SHIFT" in patch
start = wifi.index("#define PICASSO_CE_VIRT_BASE")
end = wifi.index("hakios_get_laa_mac", start) if "hakios_get_laa_mac" in wifi[start:] else len(wifi)
bridge = wifi[start:end]
fixture = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int kern_return_t;
typedef void *thread_t;
typedef void *event_t;
typedef int wait_result_t;
typedef int wait_interrupt_t;
#define KERN_SUCCESS 0
#define KERN_INVALID_ARGUMENT 4
#define KERN_RESOURCE_SHORTAGE 6
#define KERN_FAILURE 5
#define THREAD_NULL 0
#define THREAD_UNINT 0
#define THREAD_CONTINUE_NULL 0
#define TIMEOUT_URGENCY_SYS_CRITICAL 1
#define NSEC_PER_USEC 1000
#define __unused
static int thread_starts, thread_names, thread_deallocations;
static uint32_t boot_wifi_ce_irq = 1, boot_wifi_ce_poll_us = 250;
static bool PE_parse_boot_argn(const char *arg, void *out, int size)
{
    if (!strcmp(arg, "wifi_ce_irq") && size == 4) { *(uint32_t *)out = boot_wifi_ce_irq; return true; }
    if (!strcmp(arg, "wifi_ce_poll_us") && size == 4) { *(uint32_t *)out = boot_wifi_ce_poll_us; return true; }
    return false;
}
static kern_return_t kernel_thread_start(void (*entry)(void *, wait_result_t), void *argument, thread_t *out)
{
    assert(entry && !argument && out);
    ++thread_starts;
    *out = (thread_t)(uintptr_t)1;
    return KERN_SUCCESS;
}
static void thread_set_thread_name(thread_t thread, const char *name) { assert(thread); assert(name); ++thread_names; }
static void thread_deallocate(thread_t thread) { assert(thread); ++thread_deallocations; }
static void clock_interval_to_deadline(uint32_t interval, uint32_t scale, uint64_t *deadline)
{
    *deadline = (uint64_t)interval * scale;
}
static int last_urgency = -1;
static uint64_t last_leeway = 999;
static void assert_wait_deadline_with_leeway(event_t ev, wait_interrupt_t wi, int urgency, uint64_t dl, uint64_t leeway)
{
    (void)ev; (void)wi; (void)dl;
    last_urgency = urgency;
    last_leeway = leeway;
}
static void thread_block(int cont) { (void)cont; }

static int mock_attach_rc = 0;
static uint32_t mock_readback = 0xa003u;
static uint32_t mock_last_hw_intid = 0;
static int mock_attach_calls = 0;
static void (*mock_hw_handler)(void *) = NULL;
static void *mock_hw_ctx = NULL;
static bool mock_masked[1024];
static uint64_t mock_hw_count[1024];

__attribute__((weak)) int armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
    uint32_t *readback, uint64_t *router)
{
    (void)edge;
    ++mock_attach_calls;
    mock_last_hw_intid = intid;
    if (mock_attach_rc != 0) return mock_attach_rc;
    mock_hw_handler = handler;
    mock_hw_ctx = context;
    if (readback) *readback = mock_readback;
    if (router) *router = 0;
    return 0;
}
__attribute__((weak)) int armcpu_spi_mask(uint32_t intid, bool masked)
{
    if (intid < 1024) mock_masked[intid] = masked;
    return 0;
}
__attribute__((weak)) uint64_t armcpu_spi_count(uint32_t intid)
{
    return intid < 1024 ? mock_hw_count[intid] : 0;
}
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
    /* 1. Verify Picasso DT CE INTID mapping for all 12 virtual vectors 446..457 */
    const uint32_t expected[12] = {164, 113, 447, 448, 449, 118, 126, 128, 114, 151, 152, 119};
    for (uint32_t v = 0; v < 12; v++) {
        assert(picasso_ce_translate_intid(446 + v) == expected[v]);
    }

    /* 2. Real armcpu_spi_attach path (virt 448 -> hw 447 = CE2) */
    assert(gic_v3_spi_attach(448, false, handler, (void *)0x1234) == KERN_SUCCESS);
    assert(mock_attach_calls == 1 && mock_last_hw_intid == 447);
    assert(mock_masked[447] == true); /* masked on attach (IRQF_NO_AUTOEN) */
    assert(thread_starts == 1 && thread_names == 1 && thread_deallocations == 1);
    struct gic_poll_slot *slot = gic_poll_find(448);
    assert(slot && slot->hw_irq && slot->hw_attached && !slot->enabled && slot->handler == handler);

    /* Unmask -> dispatch -> verify virtual intid 448 is passed */
    gic_v3_spi_unmask(448);
    assert(slot->enabled && mock_masked[447] == false);
    mock_hw_count[447] = 1;
    mock_hw_handler(mock_hw_ctx);
    assert(fired_context == 1 && fired_intid == 1);
    assert(gic_v3_spi_count(448) == 1);

    /* Mask -> detach -> re-attach must reuse hw_attached without calling armcpu_spi_attach again */
    gic_v3_spi_mask(448);
    assert(!slot->enabled && mock_masked[447] == true);
    gic_v3_spi_detach(448);
    assert(!slot->enabled && !slot->handler && slot->intid == 0 && slot->hw_attached);
    assert(gic_v3_spi_attach(448, false, handler, (void *)0x1234) == KERN_SUCCESS);
    assert(mock_attach_calls == 1); /* reused! */

    /* 3. Fallback RT poller when armcpu_spi_attach fails or readback is unconfigured */
    mock_attach_rc = -1;
    assert(gic_v3_spi_attach(449, false, handler, (void *)0x1234) == KERN_SUCCESS);
    struct gic_poll_slot *fb = gic_poll_find(449);
    assert(fb && !fb->hw_irq && fb->hw_intid == 448);
    mock_attach_rc = 0;
    mock_readback = 0;
    assert(gic_v3_spi_attach(450, false, handler, (void *)0x1234) == KERN_SUCCESS);
    struct gic_poll_slot *fb2 = gic_poll_find(450);
    assert(fb2 && !fb2->hw_irq && fb2->hw_intid == 449);

    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "ce-irq"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-Wno-attributes", "-x", "c", "-", "-o", binary],
                   input=fixture, text=True, check=True)
    subprocess.run([binary], check=True)
print("PASS: Picasso real CE SPI bridge, RT poller fallback, and ath10k DDR ring-advance gate verified")
