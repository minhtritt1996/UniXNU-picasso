// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared production command path. Included inside the root transport namespace.
// The host harness replaces only MMIO, DMA synchronization, clock and lock primitives.
#ifndef NATIVE_UFS_TRACE
#define NATIVE_UFS_TRACE(...) do { if (gRootDiagnosticEnabled) IOLog(__VA_ARGS__); } while (0)
#endif
#ifndef NATIVE_UFS_READ_TRACE
#define NATIVE_UFS_READ_TRACE(...) NATIVE_UFS_TRACE(__VA_ARGS__)
#endif
#include "PollPause.h"

// ---------------------------------------------------------------------------
// Runtime transport recovery.
//
// Legacy behaviour: the first command that does not complete sets
// gHost.poisoned = true / gHost.ready = false and is NEVER cleared anywhere.
// Every later I/O returns kIOReturnNotReady without touching the controller
// and, because recordTransport() only reports the FIRST failure and
// NATIVE_UFS_TRACE is gated by gRootDiagnosticEnabled, without producing a
// single byte on the serial console.  That is exactly the frozen-device
// signature (disk3 "device is not ready", apfs "got err 16", 150k read
// errors, 0 PANIC, 0 NATIVE_UFS_FAILURE, WiFi heartbeat still running).
//
// JEDEC UFSHCI JESD223C 5.4.4 (UTRLCLR, offset 5Ch): writing 0 to a slot bit
// makes the host controller free that request slot's resources immediately
// and clear the matching UTRLDBR bit; writing 1 means "no change".  Linux
// ufshcd_utrl_clear() writes ~mask, and ufshcd_err_handler() performs host
// reset / link recovery / DID_REQUEUE on a timeout instead of permanently
// quarantining the adapter.  We own exactly one slot (0).
//
// ufsrec=0 keeps the legacy path as the A/B control; ufsrec=1 attempts the
// recovery for Timeout / doorbell-busy only.  Fatal controller status and
// response-protocol errors still quarantine the adapter.
#ifndef UFS_RECOVERY_LOG
#define UFS_RECOVERY_LOG(...) do { } while (0)
#endif
/* ufsrec=0 legacy quarantine, 1 UTRLCLR + Busy to APFS, 2 UTRLCLR +
 * in-driver requeue (Linux DID_REQUEUE equivalent).  Reusing the existing
 * token keeps the 995 B boot-args budget and gives an exact one-character
 * single-variable A/B against ufsrec=1. */
static int gUfsRecovery = 0;
static uint32_t gUfsPoisonEvents = 0;
static uint32_t gUfsRecoverAttempts = 0;
static uint32_t gUfsRecoverOk = 0;
static uint32_t gUfsPoisonLogged = 0;
static uint32_t gUfsRequeueAttempts = 0;
static uint32_t gUfsRequeueOk = 0;
static uint32_t gUfsTmAttempts = 0;
static uint32_t gUfsTmOk = 0;
static bool gHostDataDirty = false;
static bool gInLinkReset = false;
static uint32_t gUfsLinkResets = 0;
static uint32_t gUfsLinkResetsOk = 0;
static uint32_t gActiveSlot = 0;

static inline uint32_t hostSlotMask (void)
{
  return 1u << (gActiveSlot & 31u);
}

static inline uint8_t *hostSlotUtrd (void)
{
  return gHost.virt + (gActiveSlot & 31u) * 32u;
}

static bool hostAdvanceFreeSlot (const char *why)
{
  (void) why;
  if (!gHost.hc) return false;
  const uint32_t db = read32 (gHost.hc, 0x58);
  for (uint32_t k = 1; k < 32u; ++k) {
    const uint32_t slot = (gActiveSlot + k) & 31u;
    if (!(db & (1u << slot))) {
      UFS_RECOVERY_LOG ("UFS_SLOT_ROTATE why=%s old=%u new=%u db=%08x\n",
                        why, gActiveSlot, slot, db);
      gActiveSlot = slot;
      return true;
    }
  }
  return false;
}

/* RootCommands is included before RootQueue in the host harness; the kernel
 * include order is the reverse. Keep the prototypes visible in both orders. */
static bool hostWaitRegister (unsigned offset, uint32_t mask, uint32_t value);
static bool hostStartQueue (const char **why);
static IOReturn hostNop (void);

/* Issue one UFS task-management request through task slot 0.  This is the
 * device-side half of recovery: UTRLCLR only makes the host forget a command,
 * while the device can keep that SCSI task active and answer every later read
 * with TASK SET FULL (0x28).  The descriptor layout follows UFSHCI UTMRD:
 * 16-byte header, request UPIU at byte 16, response UPIU at byte 48. */
static IOReturn hostTaskManage (uint8_t lun, uint8_t task, uint8_t function, uint8_t *service)
{
  if (!gHost.hc || !gHost.virt || !(read32 (gHost.hc, 0x80) & 1u)) return kIOReturnNotReady;
  if (read32 (gHost.hc, 0x78) & 1u) return kIOReturnBusy;
  ++gUfsTmAttempts;
  uint8_t *tm = gHost.virt + kTmOffset;
  uint32_t *words = reinterpret_cast<uint32_t *> (tm);
  for (unsigned index = 0; index < 32; ++index) words[index] = 0;
  tm[8] = 0x0f;                  // overall command status starts invalid
  tm[16] = 0x04;                 // UPIU_TRANSACTION_TASK_REQ
  tm[18] = lun;
  tm[19] = 0;                    // task-management slot/tag 0
  tm[21] = function;
  // input_param1 is the LUN and input_param2 the task being managed, both BE32.
  tm[31] = lun;
  tm[35] = task;
  cacheCivac (tm, 128);
  hostWrite (0x20, 0x200);       // acknowledge any prior task completion bit
  hostWrite (0x78, 1);
  uint64_t deadline = 0;
  clock_interval_to_deadline (100, kMillisecondScale, &deadline);
  while (read32 (gHost.hc, 0x78) & 1u) {
    if (mach_absolute_time () >= deadline) {
      hostWrite (0x7c, ~1u);
      for (unsigned index = 0; index < 1000u && (read32 (gHost.hc, 0x78) & 1u); ++index) IODelay (10);
      UFS_RECOVERY_LOG ("UFS_TM fn=%02x lun=%u task=%u timeout db=%08x\n",
                        function, lun, task, read32 (gHost.hc, 0x78));
      return kIOReturnTimeout;
    }
    hostCpuRelax ();
  }
  cacheInvalidate (tm, 128);
  const uint32_t ocs = tm[8];
  const uint32_t rsp = tm[48];
  const uint32_t response = tm[54];
  const uint32_t result = tm[63];
  if (service) *service = static_cast<uint8_t> (result);
  if (ocs == 0 && rsp == 0x24) ++gUfsTmOk;
  UFS_RECOVERY_LOG ("UFS_TM fn=%02x lun=%u task=%u ocs=%02x rsp=%02x response=%02x service=%02x attempts=%u ok=%u\n",
                    function, lun, task, ocs, rsp, response, result,
                    gUfsTmAttempts, gUfsTmOk);
  if (ocs != 0 || rsp != 0x24 || response != 0) return kIOReturnIOError;
  return kIOReturnSuccess;
}

static void ufsRequeueNote (unsigned attempt, uint64_t lba, uint32_t ocs)
{
  (void) attempt; (void) lba; (void) ocs;
  ++gUfsRequeueAttempts;
  if (gUfsRequeueAttempts > 12u) return;
  UFS_RECOVERY_LOG ("UFS_REQUEUE #%u lba=%llx ocs=%02x attempts=%u ok=%u\n",
                    gUfsRequeueAttempts,
                    static_cast<unsigned long long> (lba), ocs,
                    gUfsRequeueAttempts, gUfsRequeueOk);
}

static void ufsPoisonNote (const char *why, uint32_t db, uint32_t is,
                           uint32_t polls, uint32_t ocs)
{
  // The host harnesses define UFS_RECOVERY_LOG as a no-op; keep the signature
  // (and these references) so -Werror -Wunused-parameter still passes there.
  (void) why; (void) db; (void) is; (void) polls; (void) ocs;
  ++gUfsPoisonEvents;
  if (gUfsPoisonLogged >= 8u) return;
  ++gUfsPoisonLogged;
  /* IS bit 2 is UIC_ERROR. The layer registers are the only evidence that
   * distinguishes LINERESET/PA, DL NAC/replay, NL, TL and DME failures; Linux
   * reads exactly these registers before choosing repair versus reset. */
  uint32_t uicpa = 0, uicdl = 0, uicnl = 0, uictl = 0, uicdme = 0;
  if ((is & 4u) && gHost.hc) {
    uicpa = read32 (gHost.hc, 0x38);
    uicdl = read32 (gHost.hc, 0x3c);
    uicnl = read32 (gHost.hc, 0x40);
    uictl = read32 (gHost.hc, 0x44);
    uicdme = read32 (gHost.hc, 0x48);
  }
  UFS_RECOVERY_LOG ("UFS_POISON #%u why=%s db=%08x is=%08x polls=%u ocs=%02x "
                    "timeout_us=%u lba=%llx result=%08x rec=%d attempts=%u ok=%u "
                    "uic=%08x/%08x/%08x/%08x/%08x\n",
                    gUfsPoisonEvents, why, db, is, polls, ocs,
                    gRootDiagnostic.timeoutUs,
                    static_cast<unsigned long long> (gRootDiagnostic.lba),
                    gRootDiagnostic.result, gUfsRecovery,
                    gUfsRecoverAttempts, gUfsRecoverOk,
                    uicpa, uicdl, uicnl, uictl, uicdme);
  (void) uicpa; (void) uicdl; (void) uicnl; (void) uictl; (void) uicdme;
}

static bool hostUicCmd3 (uint32_t cmd, uint32_t arg1, uint32_t arg2, uint32_t arg3,
                         uint32_t *outArg2, uint32_t *outArg3)
{
  if (!hostWaitRegister (0x30, 8, 8)) return false;
  hostWrite (0x20, 0x400);
  hostWrite (0x94, arg1);
  hostWrite (0x98, arg2);
  hostWrite (0x9c, arg3);
  hostWrite (0x90, cmd);
  uint64_t deadline = 0;
  clock_interval_to_deadline (500, kMillisecondScale, &deadline);
  while (!(read32 (gHost.hc, 0x20) & 0x400u) && mach_absolute_time () < deadline)
    IODelay (50);
  const bool uccs = (read32 (gHost.hc, 0x20) & 0x400u) != 0;
  hostWrite (0x20, 0x400);
  const uint32_t a2 = read32 (gHost.hc, 0x98);
  const uint32_t a3 = read32 (gHost.hc, 0x9c);
  if (outArg2) *outArg2 = a2;
  if (outArg3) *outArg3 = a3;
  return uccs && (a2 & 0xffu) == 0;
}

static bool hostUicCmd (uint32_t cmd, uint32_t arg1, uint32_t *outArg2)
{
  return hostUicCmd3 (cmd, arg1, 0, 0, outArg2, nullptr);
}

static bool hostSetGear (uint32_t targetGear, const char *why)
{
  (void) why;
  if (!gHost.hc || targetGear < 1u || targetGear > 3u) return false;
  uint32_t txValue = 0, rxValue = 0, status = 0;
  if (!hostUicCmd3 (0x01, 0x15680000u, 0, 0, &status, &txValue) ||
      !hostUicCmd3 (0x01, 0x15830000u, 0, 0, &status, &rxValue)) {
    UFS_RECOVERY_LOG ("UFS_GEAR_SET failed why=%s stage=get hcs=%08x\n",
                      why, read32 (gHost.hc, 0x30));
    return false;
  }
  const uint32_t txGear = txValue & 0xffu;
  const uint32_t rxGear = rxValue & 0xffu;
  if (txGear <= targetGear && rxGear <= targetGear) return true;
  if (!hostUicCmd3 (0x02, 0x15680000u, 0, targetGear, &status, nullptr) ||
      !hostUicCmd3 (0x02, 0x15830000u, 0, targetGear, &status, nullptr)) {
    UFS_RECOVERY_LOG ("UFS_GEAR_SET failed why=%s stage=set tx=%u rx=%u target=%u hcs=%08x\n",
                      why, txGear, rxGear, targetGear, read32 (gHost.hc, 0x30));
    return false;
  }
  hostWrite (0x20, 0x10);
  if (!hostUicCmd3 (0x02, 0x15710000u, 0, 0x11, &status, nullptr)) {
    UFS_RECOVERY_LOG ("UFS_GEAR_SET failed why=%s stage=pwrmode tx=%u rx=%u target=%u hcs=%08x\n",
                      why, txGear, rxGear, targetGear, read32 (gHost.hc, 0x30));
    return false;
  }
  uint64_t deadline = 0;
  clock_interval_to_deadline (100, kMillisecondScale, &deadline);
  while (!(read32 (gHost.hc, 0x20) & 0x10u) && mach_absolute_time () < deadline)
    IODelay (50);
  const bool upms = (read32 (gHost.hc, 0x20) & 0x10u) != 0;
  hostWrite (0x20, 0x10);
  const uint32_t upmcrs = (read32 (gHost.hc, 0x30) >> 8) & 7u;
  UFS_RECOVERY_LOG ("UFS_GEAR_SET why=%s tx=%u rx=%u -> target=%u upmcrs=%u hcs=%08x\n",
                    why, txGear, rxGear, targetGear, upmcrs, read32 (gHost.hc, 0x30));
  (void) upmcrs;
  return upms;
}

static void hostPrepareNopRetry (void)
{
  const uint32_t curIs = read32 (gHost.hc, 0x20);
  if (curIs) hostWrite (0x20, curIs);
  if (read32 (gHost.hc, 0x58) & hostSlotMask ()) {
    hostWrite (0x5c, ~hostSlotMask ());
    uint64_t deadline = 0;
    clock_interval_to_deadline (10, kMillisecondScale, &deadline);
    while ((read32 (gHost.hc, 0x58) & hostSlotMask ()) && mach_absolute_time () < deadline)
      IODelay (10);
    if (read32 (gHost.hc, 0x58) & hostSlotMask ())
      hostAdvanceFreeSlot ("nop_retry");
  }
  gHost.poisoned = false;
  gHost.ready = true;
}

static bool hostResetLink (const char *why)
{
  (void) why;
  if (gInLinkReset || !gHost.hc || !gHost.virt) return false;
  gInLinkReset = true;
  ++gUfsLinkResets;

  static uint8_t savedUcd[512];
  memcpy (savedUcd, gHost.virt + kUcdOffset, sizeof (savedUcd));

  const uint32_t hcsBefore = read32 (gHost.hc, 0x30);
  uint32_t eprArg2 = 0xffffffffu, rstArg2 = 0xffffffffu;
  uint32_t enArg2 = 0xffffffffu, lsArg2 = 0xffffffffu;
  const char *qwhy = nullptr;
  bool qok = false;
  IOReturn nop = kIOReturnNotReady;
  bool nopOk = false;
  unsigned stage = 1;

  for (unsigned attempt = 0; attempt < 2u && !nopOk; ++attempt) {
    hostWrite (0x24, 0);
    hostWrite (0x60, 0);
    hostWrite (0x80, 0);
    hostWaitRegister (0x60, 1, 0);
    hostWaitRegister (0x80, 1, 0);

    (void) read32 (gHost.hc, 0x38);
    (void) read32 (gHost.hc, 0x3c);
    (void) read32 (gHost.hc, 0x40);
    (void) read32 (gHost.hc, 0x44);
    (void) read32 (gHost.hc, 0x48);
    hostWrite (0x20, read32 (gHost.hc, 0x20));

    qwhy = nullptr;
    qok = false;
    hostUicCmd (0x15, 0, &eprArg2);  // DME_ENDPOINT_RESET
    hostWrite (0x20, read32 (gHost.hc, 0x20));
    IODelay (5000);
    if (hostWaitRegister (0x30, 1, 1)) {
      qok = hostStartQueue (&qwhy);
      if (qok) {
        for (unsigned retry = 0; retry < 5u; ++retry) {
          hostPrepareNopRetry ();
          nop = hostNop ();
          if (nop == kIOReturnSuccess) {
            nopOk = true;
            break;
          }
          IODelay (10000);
        }
      }
    }
  }

  if (nopOk && gUfsLinkResets >= 4u) hostSetGear (2u, "link_reset");

  memcpy (gHost.virt + kUcdOffset, savedUcd, sizeof (savedUcd));
  cacheCivac (gHost.virt + kUcdOffset, sizeof (savedUcd));
  gInLinkReset = false;

  if (nopOk) ++gUfsLinkResetsOk;
  (void) rstArg2;
  (void) enArg2;
  (void) lsArg2;
  (void) hcsBefore;
  (void) stage;
  UFS_RECOVERY_LOG ("UFS_LINK_RESET #%u ok=%d stage=%u why=%s hcs0=%08x hcs=%08x epr=%08x rst=%08x en=%08x ls=%08x q=%d nop=%08x is=%08x db=%08x\n",
                    gUfsLinkResets, nopOk ? 1 : 0, stage, why, hcsBefore,
                    read32 (gHost.hc, 0x30), eprArg2, rstArg2, enArg2, lsArg2,
                    qok ? 1 : 0, static_cast<unsigned> (nop), read32 (gHost.hc, 0x20), read32 (gHost.hc, 0x58));
  return nopOk;
}

static bool hostRecoverSlot0 (const char *why)
{
  (void) why;
  ++gUfsRecoverAttempts;
  if (!gHost.hc) return false;
  // UTRLCLR is only legal while the request list is running (JESD223C 5.4.4).
  if (!(read32 (gHost.hc, 0x60) & 1u)) return false;
  hostWrite (0x5c, ~hostSlotMask ());
  for (unsigned i = 0; i < 1000u; ++i) {
    if (!(read32 (gHost.hc, 0x58) & hostSlotMask ())) break;
    IODelay (10);
  }
  uint32_t db = read32 (gHost.hc, 0x58);
  uint32_t is = read32 (gHost.hc, 0x20);
  if ((db & hostSlotMask ()) || (is & kUfsFatalStatus)) {
    const bool rotated = !(is & kUfsFatalStatus) && gUfsRecovery >= 2 && hostAdvanceFreeSlot (why);
    if (rotated && !gInLinkReset && hostResetLink (why)) {
      gHost.poisoned = false;
      gHost.ready = true;
      ++gUfsRecoverOk;
      if (gUfsRecoverOk <= 8u)
        UFS_RECOVERY_LOG ("UFS_RECOVER #%u why=%s db=%08x is=%08x rsr=%x poison=%u\n",
                          gUfsRecoverOk, why, db, is,
                          read32 (gHost.hc, 0x60), gUfsPoisonEvents);
      return true;
    }
    return false;
  }
  /* UTRLCLR releases only the host-side slot. A UIC_ERROR latched in IS is
   * write-one-to-clear; leaving it pending keeps the UniPro error state
   * visible across every requeue. Fatal bits were rejected above, so clear
   * the remaining pending causes after the slot is released. */
  if (is) hostWrite (0x20, is);
  is = read32 (gHost.hc, 0x20);
  if (is & kUfsFatalStatus) return false;
  /* If the timed-out request was a SCSI command, tell the device to abort
   * task tag 0 as well.  Without this half the first retry completes quickly
   * but with SCSI TASK SET FULL (0x28), exactly as observed on hardware.  If
   * aborting the individual task fails, use a logical-unit reset as the next
   * bounded recovery step; both are task-management requests, not writes. */
  if (gRootDiagnostic.type == 1) {
    uint8_t service = 0xff;
    IOReturn tm = hostTaskManage (gRootDiagnostic.lun, static_cast<uint8_t> (gActiveSlot), 0x01, &service);  // UFS_ABORT_TASK
    if (tm != kIOReturnSuccess || service != 0) {
      UFS_RECOVERY_LOG ("UFS_TM_ABORT failed result=%08x service=%02x; trying logical reset\n",
                        static_cast<unsigned> (tm), service);
      service = 0xff;
      tm = hostTaskManage (gRootDiagnostic.lun, 0, 0x08, &service);       // UFS_LOGICAL_RESET
    }
    if (tm != kIOReturnSuccess || service != 0) {
      UFS_RECOVERY_LOG ("UFS_TM recovery failed result=%08x service=%02x\n",
                        static_cast<unsigned> (tm), service);
      if (!(gUfsRecovery >= 2 && hostResetLink (why))) return false;
    }
  }
  gHost.poisoned = false;
  gHost.ready = true;
  ++gUfsRecoverOk;
  if (gUfsRecoverOk <= 8u)
    UFS_RECOVERY_LOG ("UFS_RECOVER #%u why=%s db=%08x is=%08x rsr=%x poison=%u\n",
                      gUfsRecoverOk, why, db, is,
                      read32 (gHost.hc, 0x60), gUfsPoisonEvents);
  return true;
}

struct HardwareTransferPort {
  uint64_t deadline, lastClock;
  uint32_t tracePoll;
  // Polling only observes the submitted slot. Re-ringing or restarting the
  // request list here can race completion and reuse DMA still owned by the HC.
  void beginPoll (uint32_t poll) {
    tracePoll = poll;
    if (poll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT poll=begin\n");
  }
  uint32_t doorbell () {
    uint32_t value = read32 (gHost.hc, 0x58);
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT poll invalidate0 doorbell=%x\n", value);
    return (value & hostSlotMask ()) ? 1u : 0u;
  }
  uint32_t interrupt () {
    uint32_t value = read32 (gHost.hc, 0x20);
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT poll invalidate0 interrupt=%x\n", value);
    return value;
  }
  uint32_t completedOcs () {
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT poll invalidate0 ocs=begin\n");
    cacheInvalidate (hostSlotUtrd (), 64);
    uint32_t value = *reinterpret_cast<volatile uint32_t *> (hostSlotUtrd () + 8) & 0xff;
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT poll invalidate0 ocs=%x\n", value);
    return value;
  }
  bool expired () {
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT clock=begin\n");
    uint64_t now = mach_absolute_time ();
    lastClock = now;
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT clock=end now=%llx deadline=%llx\n", now, deadline);
    return now >= deadline;
  }
  void delay () {
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT delay=begin mode=cpu-yield hints=%u\n", kUfsPollPauseHintCount);
    ufsPollPause (hostCpuRelax);
    if (tracePoll == 1) NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT delay=end mode=cpu-yield\n");
  }
};

static void putBe32 (uint8_t *at, uint32_t value)
{
  at[0] = static_cast<uint8_t> (value >> 24);
  at[1] = static_cast<uint8_t> (value >> 16);
  at[2] = static_cast<uint8_t> (value >> 8);
  at[3] = static_cast<uint8_t> (value);
}

static uint32_t loadBe32 (const uint8_t *at)
{
  return (uint32_t (at[0]) << 24) | (uint32_t (at[1]) << 16) | (uint32_t (at[2]) << 8) | at[3];
}

// Issue the UPIU already placed at gHost.virt + kUcdOffset through request slot 0. `direction` is
// the UTRD data direction (0 none, 1 from host, 2 to host). Direction 1 is reachable only through hostWrite4k, which
// confines it to the persistent store window. Returns the overall command status
// (0 = completed) in *ocs. Timeout/fatal status quarantines the allocation.
static IOReturn hostSubmit (uint32_t direction, uint32_t dataBytes, uint32_t timeoutUs, uint32_t *ocs)
{
  *ocs = 15;
  if (!timeoutUs || dataBytes > kDataMax || (dataBytes & 3) ||
      (dataBytes ? (direction != 1 && direction != 2) : direction != 0)) return kIOReturnBadArgument;
  if (gHost.poisoned) return kIOReturnNotReady;
  uint32_t doorbell = read32 (gHost.hc, 0x58) & hostSlotMask ();
  uint32_t interrupt = read32 (gHost.hc, 0x20);
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT begin db=%x is=%x\n", doorbell, interrupt);
  if (doorbell != 0) {
    ufsPoisonNote ("submit_doorbell", doorbell, interrupt, 0, 15);
    // A still-set doorbell is a slot the controller has not released, not a
    // dead adapter.  Release it and let the upper layer retry this I/O.
    if (gUfsRecovery && hostRecoverSlot0 ("submit_doorbell"))
      return kIOReturnBusy;
    gHost.poisoned = true;
    gHost.ready = false;
    return recordTransport (kIOReturnBusy, *ocs);
  }
  if (interrupt & kUfsFatalStatus) {
    ufsPoisonNote ("submit_fatal", doorbell, interrupt, 0, 15);
    gHost.poisoned = true;
    gHost.ready = false;
    return recordTransport (kIOReturnIOError, *ocs);
  }
  gRootDiagnostic.command++;
  gRootDiagnostic.type = gHost.virt[kUcdOffset];
  gRootDiagnostic.lun = gHost.virt[kUcdOffset + 2];
  gRootDiagnostic.opcode = gHost.virt[kUcdOffset + (gRootDiagnostic.type == 1 ? 16 : 12)];
  gRootDiagnostic.scsi = 0xffff;
  gRootDiagnostic.response = 0;
  gRootDiagnostic.protocol = 0;
  gRootDiagnostic.residual = 0;
  gRootDiagnostic.sense = 0;
  uint8_t *utrd = hostSlotUtrd ();
  uint64_t ucdPhys = gHost.phys + kUcdOffset;
  uint32_t *words = reinterpret_cast<uint32_t *> (utrd);
  for (unsigned index = 0; index < 8; index++) {
    words[index] = 0;
  }
  words[0] = 0x10000000U | (direction << 25);
  words[2] = 0x0fU;
  words[4] = static_cast<uint32_t> (ucdPhys);
  words[5] = static_cast<uint32_t> (ucdPhys >> 32);
  words[6] = (512U >> 2) | ((kRspOffset >> 2) << 16);
  constexpr uint32_t kPrdtMaxChunk = 262144U; // JESD223C PRDT Data Byte Count max is 256 KiB (18-bit 0-based).
  uint32_t prdtCount = dataBytes ? ((dataBytes + kPrdtMaxChunk - 1U) / kPrdtMaxChunk) : 0U;
  words[7] = prdtCount | ((kPrdtOffset >> 2) << 16);
  if (dataBytes) {
    uint64_t dataPhys = gHost.phys + kDataOffset;
    uint32_t *prd = reinterpret_cast<uint32_t *> (gHost.virt + kUcdOffset + kPrdtOffset);
    uint32_t rem = dataBytes;
    for (uint32_t idx = 0; idx < prdtCount; ++idx) {
      uint32_t chunk = rem > kPrdtMaxChunk ? kPrdtMaxChunk : rem;
      prd[idx * 4 + 0] = static_cast<uint32_t> (dataPhys);
      prd[idx * 4 + 1] = static_cast<uint32_t> (dataPhys >> 32);
      prd[idx * 4 + 2] = 0;
      prd[idx * 4 + 3] = chunk - 1U;
      dataPhys += chunk;
      rem -= chunk;
    }
  }
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT utrd=end\n");
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT cache_clean=begin\n");
  if (direction == 1 && dataBytes) {
    cacheCivac (gHost.virt, kDataOffset + dataBytes);
    gHostDataDirty = false;
  } else {
    cacheCivac (gHost.virt, kDataOffset);
  }
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT cache_clean=end\n");
  hostWrite (0x20, 1);  // Acknowledge completion only; preserve error evidence.
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT is_ack=end\n");
  HardwareTransferPort port;
  port.tracePoll = 0;
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT deadline=begin timeout_us=%u\n", timeoutUs);
  clock_interval_to_deadline (timeoutUs, kMicrosecondScale, &port.deadline);
  port.lastClock = mach_absolute_time ();
  gRootDiagnostic.startTick = port.lastClock;
  gRootDiagnostic.deadlineTick = port.deadline;
  gRootDiagnostic.timeoutUs = timeoutUs;
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT deadline=end value=%llx\n", port.deadline);
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT doorbell=begin\n");
  hostWrite (0x58, hostSlotMask ());
  gRootDiagnostic.submitted = 1;
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT doorbell=end\n");
  UfsTransferPoll state;
  UfsTransferEnd end = pollUfsTransfer (port, state);
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT poll=end result=%u polls=%u ocs=%x db=%x is=%x\n",
                    static_cast<unsigned> (end), state.polls, state.ocs,
                    state.doorbellSeen, state.interruptSeen);
  gRootDiagnostic.polls = state.polls;
  gRootDiagnostic.dbSeen = state.doorbellSeen;
  gRootDiagnostic.isSeen = state.interruptSeen;
  gRootDiagnostic.dbLast = state.doorbellLast;
  gRootDiagnostic.isLast = state.interruptLast;
  gRootDiagnostic.deadlineSample = state.deadlineSample;
  gRootDiagnostic.lastTick = port.lastClock;
  *ocs = state.ocs;
  if (end != UfsTransferEnd::Completed) {
    ufsPoisonNote (end == UfsTransferEnd::Timeout ? "poll_timeout" : "poll_fatal",
                   state.doorbellLast, state.interruptLast, state.polls, state.ocs);
    // No cancel/reset/retry: the controller may still own the buffer, even
    // with DB=0.  Keep it allocated and prohibit all subsequent CPU writes.
    // With ufsrec=1, UTRLCLR explicitly frees slot 0 first (JESD223C 5.4.4),
    // so the buffer is no longer owned and a retry is safe.  Fatal controller
    // status is never recovered from.
    if (gUfsRecovery && end == UfsTransferEnd::Timeout &&
        hostRecoverSlot0 ("poll_timeout"))
      return kIOReturnBusy;
    gHost.poisoned = true;
    gHost.ready = false;
    return recordTransport (end == UfsTransferEnd::Timeout ? kIOReturnTimeout : kIOReturnIOError, *ocs);
  }
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT response invalidate=begin\n");
  cacheInvalidate (gHost.virt, (direction == 2 && dataBytes) ? (kDataOffset + dataBytes) : kDataOffset);
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT response invalidate=end\n");
  gRootDiagnostic.response = loadBe32 (gHost.virt + kUcdOffset + kRspOffset);
  NATIVE_UFS_TRACE ("NATIVE_UFS_SUBMIT response read=end word0=%08x\n", gRootDiagnostic.response);
  return recordTransport (*ocs == 0 ? kIOReturnSuccess : kIOReturnIOError, *ocs);
}

static bool hostClearUcd (void)
{
  NATIVE_UFS_TRACE ("NATIVE_UFS_UCD clear=begin\n");
  if (gHost.poisoned) {
    NATIVE_UFS_TRACE ("NATIVE_UFS_UCD clear=failed reason=poisoned\n");
    return false;
  }
  // Preflight may reject before a new command is submitted. Do not label the
  // previous command's timing/poll samples as belonging to this attempt.
  gRootDiagnostic.submitted = 0;
  gRootDiagnostic.polls = gRootDiagnostic.dbSeen = gRootDiagnostic.isSeen = 0;
  gRootDiagnostic.dbLast = gRootDiagnostic.isLast = gRootDiagnostic.deadlineSample = 0;
  gRootDiagnostic.startTick = gRootDiagnostic.lastTick = gRootDiagnostic.deadlineTick = 0;
  gRootDiagnostic.timeoutUs = 0;
  // Check before touching the command/response area, not just before ringing.
  uint32_t doorbell = read32 (gHost.hc, 0x58) & hostSlotMask ();
  if (doorbell != 0) {
    ufsPoisonNote ("clear_doorbell", doorbell, read32 (gHost.hc, 0x20), 0, 15);
    if (gUfsRecovery && hostRecoverSlot0 ("clear_doorbell")) {
      // Slot 0 released: the controller no longer owns the UCD, so clearing
      // and rebuilding it below is safe.
      doorbell = read32 (gHost.hc, 0x58) & hostSlotMask ();
    } else {
      gHost.poisoned = true;
      gHost.ready = false;
      recordTransport (kIOReturnBusy, 15);
      NATIVE_UFS_TRACE ("NATIVE_UFS_UCD clear=failed reason=busy db=%x\n", doorbell);
      return false;
    }
  }
  uint32_t interrupt = read32 (gHost.hc, 0x20);
  if (interrupt & kUfsFatalStatus) {
    ufsPoisonNote ("clear_fatal", doorbell, interrupt, 0, 15);
    gHost.poisoned = true;
    gHost.ready = false;
    recordTransport (kIOReturnIOError, 15);
    NATIVE_UFS_TRACE ("NATIVE_UFS_UCD clear=failed reason=fatal is=%x\n", interrupt);
    return false;
  }
  constexpr unsigned kPrdtMaxEntries = (kDataMax + 262143U) / 262144U;
  static_assert (kUcdOffset + kPrdtOffset + kPrdtMaxEntries * 16U <= kDataOffset, "PRDT overlaps data");
  uint32_t *words = reinterpret_cast<uint32_t *> (gHost.virt + kUcdOffset);
  for (unsigned index = 0; index < (kPrdtOffset + kPrdtMaxEntries * 16U) / 4; index++) {
    words[index] = 0;
  }
  NATIVE_UFS_TRACE ("NATIVE_UFS_UCD clear=end\n");
  return true;
}

static IOReturn hostProtocolError (uint32_t reason)
{
  ufsPoisonNote ("protocol", read32 (gHost.hc, 0x58),
                 read32 (gHost.hc, 0x20), 0, gRootDiagnostic.ocs);
  gRootDiagnostic.protocol = reason;
  gHost.ready = false;
  gHost.poisoned = true;
  return recordTransport (kIOReturnIOError, gRootDiagnostic.ocs);
}

// Validate a completed response before interpreting zero-filled status bytes.
// Protocol codes: 1 type, 2 task tag, 3 LUN, 4 length/EHS, 5 query echo,
// 6 short/overrun transfer, 7 nonzero NOP result.
static IOReturn hostResponseHeader (uint8_t type, uint8_t lun, uint8_t tag)
{
  const uint8_t *rsp = gHost.virt + kUcdOffset + kRspOffset;
  if (rsp[0] != type) return hostProtocolError (1);
  if (rsp[3] != tag) return hostProtocolError (2);
  if (rsp[2] != lun) return hostProtocolError (3);
  unsigned length = (unsigned (rsp[10]) << 8) | rsp[11];
  if (rsp[8] || length > 512 - 32) return hostProtocolError (4);
  return kIOReturnSuccess;
}

static IOReturn hostNop (void)
{
  NATIVE_UFS_TRACE ("NATIVE_UFS_NOP begin\n");
  if (!hostClearUcd ()) {
    NATIVE_UFS_TRACE ("NATIVE_UFS_NOP clear=failed\n");
    return kIOReturnNotReady;
  }
  gHost.virt[kUcdOffset + 3] = 1;
  uint32_t ocs = 15;
  IOReturn result = hostSubmit (0, 0, 200000, &ocs);
  NATIVE_UFS_TRACE ("NATIVE_UFS_NOP submit_result=%x ocs=%x\n",
                    static_cast<unsigned> (result), ocs);
  if (result != kIOReturnSuccess) return result;
  result = hostResponseHeader (0x20, 0, 1);
  if (result != kIOReturnSuccess) return result;
  const uint8_t *rsp = gHost.virt + kUcdOffset + kRspOffset;
  if (rsp[10] || rsp[11]) return hostProtocolError (4);
  if (rsp[6] || rsp[7]) return hostProtocolError (7);
  return kIOReturnSuccess;
}

// Run a SCSI command. direction 0: no data, 1: host -> device from the DMA data area (already filled by the caller), 2: device
// -> host into the DMA data area. Callers other than hostWrite4k never pass direction 1.
static IOReturn hostScsiDir (uint8_t lun, const uint8_t *cdb, unsigned cdbLength, unsigned direction, uint32_t dataBytes,
                             uint32_t timeoutUs, uint32_t *scsiStatus, unsigned taskSetRetry = 0)
{
  *scsiStatus = 0xffff;
  if (!cdb || !cdbLength || cdbLength > 16 || dataBytes > kDataMax || direction > 2 ||
      (dataBytes & 3) || (dataBytes ? !direction : direction)) return kIOReturnBadArgument;
  if (!hostClearUcd ()) return kIOReturnNotReady;
  uint8_t *ucd = gHost.virt + kUcdOffset;
  ucd[0] = 0x01;                      // COMMAND UPIU
  ucd[1] = direction == 2 ? 0x40 : direction == 1 ? 0x20 : 0x00;   // R: data in, W: data out
  ucd[2] = lun;
  putBe32 (ucd + 12, dataBytes);
  for (unsigned index = 0; index < cdbLength; index++) {
    ucd[16 + index] = cdb[index];
  }
  uint32_t ocs = 0xf;
  IOReturn status = hostSubmit (direction ? direction : 0U, dataBytes, timeoutUs, &ocs);
  /* ufsrec=2: UTRLCLR has already released slot 0 (chain-630 proved 8/8
   * recoveries), but handing kIOReturnBusy to APFS made the media read fail
   * -> xpcproxy could not exec -> EXC_CORPSE storm -> whole UI frozen
   * (14:35 live capture: UFS_RECOVER 5/5, then NATIVE_UFS_READ result=
   * e00002d5).  Linux answers a timed-out command with DID_REQUEUE, i.e.
   * the driver resubmits it, never a Busy to the block layer.  The UPIU,
   * UTRD and data buffer are still intact, so hostSubmit() is idempotent.
   * Only a clean recovery (poisoned cleared) is requeued; fatal/protocol
   * errors still quarantine. */
  for (unsigned retry = 0;
       gUfsRecovery >= 2 && status == kIOReturnBusy && !gHost.poisoned &&
       retry < 3u; ++retry) {
    ufsRequeueNote (retry + 1u, gRootDiagnostic.lba, ocs);
    ocs = 0xf;
    status = hostSubmit (direction ? direction : 0U, dataBytes, timeoutUs, &ocs);
  }
  if (gUfsRequeueAttempts && status == kIOReturnSuccess) ++gUfsRequeueOk;
  if (status != kIOReturnSuccess) return status;
  status = hostResponseHeader (0x21, lun, 0);
  if (status != kIOReturnSuccess) return status;
  const uint8_t *rsp = ucd + kRspOffset;
  *scsiStatus = (uint32_t (rsp[6]) << 8) | rsp[7];
  gRootDiagnostic.scsi = *scsiStatus;
  gRootDiagnostic.residual = loadBe32 (rsp + 12);
  unsigned length = (unsigned (rsp[10]) << 8) | rsp[11];
  if (length) {
    unsigned senseLength = (unsigned (rsp[32]) << 8) | rsp[33];
    if (length < 2 || senseLength > length - 2) return hostProtocolError (4);
    const uint8_t *sense = rsp + 34;
    if (senseLength >= 14 && ((sense[0] & 0x7f) == 0x70 || (sense[0] & 0x7f) == 0x71))
      gRootDiagnostic.sense = (uint32_t (sense[2] & 15) << 16) | (uint32_t (sense[12]) << 8) | sense[13];
    else if (senseLength >= 4 && ((sense[0] & 0x7f) == 0x72 || (sense[0] & 0x7f) == 0x73))
      gRootDiagnostic.sense = (uint32_t (sense[1] & 15) << 16) | (uint32_t (sense[2]) << 8) | sense[3];
  }
  if (!*scsiStatus && ((rsp[1] & 0x60) || gRootDiagnostic.residual)) return hostProtocolError (6);
  IOReturn result = *scsiStatus == 0 ? kIOReturnSuccess : kIOReturnNotReady;
  gRootDiagnostic.result = static_cast<uint32_t> (result);
  /* TASK SET FULL means the device still owns a previous task even though the
   * host slot is free.  Abort/reset that task and resubmit this command in
   * the driver; returning NotReady here is what turns one UFS timeout into a
   * permanent stream of APFS/dyld read failures. */
  if ((*scsiStatus & 0xffu) == 0x28u && gUfsRecovery >= 2 && taskSetRetry < 3u &&
      hostRecoverSlot0 ("task_set_full")) {
    ufsRequeueNote (taskSetRetry + 1u, gRootDiagnostic.lba, 0x28);
    return hostScsiDir (lun, cdb, cdbLength, direction, dataBytes, timeoutUs,
                        scsiStatus, taskSetRetry + 1u);
  }
  if ((*scsiStatus & 0xffu) == 0x02u &&
      ((gRootDiagnostic.sense >> 16) == 0x06u || (*scsiStatus >> 8) == 0x01u) &&
      gUfsRecovery >= 2 && taskSetRetry < 3u) {
    UFS_RECOVERY_LOG ("UFS_SCSI_RETRY lba=%llx scsi=%04x sense=%06x retry=%u\n",
                      static_cast<unsigned long long> (gRootDiagnostic.lba),
                      *scsiStatus, gRootDiagnostic.sense, taskSetRetry + 1u);
    return hostScsiDir (lun, cdb, cdbLength, direction, dataBytes, timeoutUs,
                        scsiStatus, taskSetRetry + 1u);
  }
  return result;
}

// The original read-only entry point: data, when present, always flows device -> host.
static IOReturn hostScsi (uint8_t lun, const uint8_t *cdb, unsigned cdbLength, bool toHost, uint32_t dataBytes,
                          uint32_t timeoutUs, uint32_t *scsiStatus)
{
  if (dataBytes && !toHost) { *scsiStatus = 0xffff; return kIOReturnBadArgument; }
  return hostScsiDir (lun, cdb, cdbLength, dataBytes ? 2U : 0U, dataBytes, timeoutUs, scsiStatus);
}

// Query read request (opcode 0x03 READ ATTRIBUTE / 0x05 READ FLAG). Returns the value field.
static IOReturn hostQueryRead (uint8_t opcode, uint8_t idn, uint32_t *value)
{
  if (!value || (opcode != 3 && opcode != 5)) return kIOReturnBadArgument;
  NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY begin opcode=%02x idn=%02x\n", opcode, idn);
  if (!hostClearUcd ()) {
    NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY clear=failed\n");
    return kIOReturnNotReady;
  }
  uint8_t *ucd = gHost.virt + kUcdOffset;
  ucd[0] = 0x16;                      // QUERY REQUEST
  ucd[3] = 1;
  ucd[5] = 0x01;                      // standard read request (header dword 1, byte 1)
  ucd[12] = opcode;
  ucd[13] = idn;
  uint32_t ocs = 0xf;
  NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY submit=begin\n");
  IOReturn status = hostSubmit (0, 0, 200000, &ocs);
  NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY submit=end result=%08x ocs=%x\n",
                    static_cast<unsigned> (status), ocs);
  if (status != kIOReturnSuccess) {
    return status;
  }
  NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY response header=begin\n");
  status = hostResponseHeader (0x36, 0, 1);
  NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY response header=end result=%08x protocol=%u\n",
                    static_cast<unsigned> (status), gRootDiagnostic.protocol);
  if (status != kIOReturnSuccess) return status;
  const uint8_t *rsp = ucd + kRspOffset;
  if (rsp[10] || rsp[11]) {
    NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY response reject=length\n");
    return hostProtocolError (4);
  }
  if (rsp[12] != opcode || rsp[13] != idn || rsp[14] || rsp[15]) {
    NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY response reject=echo\n");
    return hostProtocolError (5);
  }
  if (rsp[6] != 0) {
    NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY response reject=result code=%02x\n", rsp[6]);
    gRootDiagnostic.result = static_cast<uint32_t> (kIOReturnError);
    return kIOReturnError;
  }
  *value = loadBe32 (rsp + 20);
  NATIVE_UFS_TRACE ("NATIVE_UFS_QUERY response=end value=%x\n", *value);
  return kIOReturnSuccess;
}

// Accessed under gHost.lock. Keep boot read boundaries bounded even if APFS
// performs many requests while looking for the root volume.
static unsigned gRootReadTraceCount = 0;

// Read `blocks` (<= kDataMax / 4096) 4096-byte blocks of LUN `lun` starting at `lba` into dst.
static IOReturn hostRead4k (uint8_t lun, uint64_t lba, uint32_t blocks, void *dst)
{
  if (!dst || !blocks || blocks > kDataMax / 4096 || lba > 0xffffffffULL - (blocks - 1)) {
    return kIOReturnBadArgument;
  }
  if (!gHost.lock) return kIOReturnNotReady;
  IOLockLock (gHost.lock);
  // A preceding request may have quarantined the host while this reader
  // waited for the lock. Do not touch its DMA or misreport a parameter error.
  if (!gHost.ready || gHost.poisoned) {
    IOLockUnlock (gHost.lock);
    return kIOReturnNotReady;
  }
  const bool traceRead = gRootReadTraceCount < 8;
  if (traceRead) {
    ++gRootReadTraceCount;
    NATIVE_UFS_READ_TRACE ("NATIVE_UFS_READ begin sample=%u lun=%u lba=%llx blocks=%u\n",
                          gRootReadTraceCount, lun, static_cast<unsigned long long> (lba), blocks);
  }
  const uint32_t commandBefore = gRootDiagnostic.command;
  gRootDiagnostic.lba = lba;
  uint8_t cdb[10] = { 0x28, 0, uint8_t (lba >> 24), uint8_t (lba >> 16), uint8_t (lba >> 8), uint8_t (lba),
                      0, uint8_t (blocks >> 8), uint8_t (blocks), 0 };
  uint32_t scsi = 0;
  IOReturn status = hostScsi (lun, cdb, 10, true, blocks * 4096U, 1000000, &scsi);
  if (status == kIOReturnSuccess) {
    memcpy (dst, gHost.virt + kDataOffset, blocks * 4096U);
  }
  if (traceRead || status != kIOReturnSuccess) {
    if (gRootDiagnostic.command != commandBefore) {
      NATIVE_UFS_READ_TRACE ("NATIVE_UFS_READ end result=%08x lba=%llx blocks=%u command=%u polls=%u ocs=%x scsi=%x protocol=%u\n",
                            static_cast<unsigned> (status), static_cast<unsigned long long> (lba), blocks,
                            gRootDiagnostic.command, gRootDiagnostic.polls, gRootDiagnostic.ocs,
                            scsi, gRootDiagnostic.protocol);
    } else {
      NATIVE_UFS_READ_TRACE ("NATIVE_UFS_READ end result=%08x lba=%llx blocks=%u command_started=0 scsi=%x\n",
                            static_cast<unsigned> (status), static_cast<unsigned long long> (lba), blocks, scsi);
    }
  }
  if (traceRead && gRootReadTraceCount == 8) {
    NATIVE_UFS_READ_TRACE ("NATIVE_UFS_READ sample limit reached; further successful reads are quiet\n");
  }
  IOLockUnlock (gHost.lock);
  return status;
}

// ---- Persistent store and log windows ------------------------------------------------------------------------------
// The only place this driver writes. Three windows of 4096-byte LBAs on LUN 0 (Data, aux and diagnostic log/export),
// each opened once by its integration after it has proved that the window lies inside the userdata partition and clear of the
// root image; every write is checked against them again here, so nothing outside them can be written even if a caller is wrong.
static bool gStoreOpen = false, gLogOpen = false, gAuxOpen = false;
static uint64_t gStoreFirst = 0, gStoreBlocks = 0, gLogFirst = 0, gLogBlocks = 0;
static uint64_t gAuxFirst = 0, gAuxBlocks = 0;

static bool hostLogOpen (uint64_t first, uint64_t blocks)
{
  if (gLogOpen || !blocks || first > 0xffffffffULL || blocks > 0xffffffffULL - first) return false;
  if (gStoreOpen && first < gStoreFirst + gStoreBlocks && gStoreFirst < first + blocks) return false;
  if (gAuxOpen && first < gAuxFirst + gAuxBlocks && gAuxFirst < first + blocks) return false;
  gLogFirst = first;
  gLogBlocks = blocks;
  gLogOpen = true;
  return true;
}

static bool hostInWindow (uint64_t lba, uint32_t blocks)
{
  if (gStoreOpen && lba >= gStoreFirst && lba - gStoreFirst < gStoreBlocks && blocks <= gStoreBlocks - (lba - gStoreFirst)) return true;
  if (gAuxOpen && lba >= gAuxFirst && lba - gAuxFirst < gAuxBlocks && blocks <= gAuxBlocks - (lba - gAuxFirst)) return true;
  return gLogOpen && lba >= gLogFirst && lba - gLogFirst < gLogBlocks && blocks <= gLogBlocks - (lba - gLogFirst);
}

// A small board-owned window just below the Data store (the LSP blob and the pipeline cache). It is a third
// window so its writes stay out of the overlay's page slots and out of the log/export window.
static bool hostAuxOpen (uint64_t first, uint64_t blocks)
{
  if (gAuxOpen || !blocks || first > 0xffffffffULL || blocks > 0xffffffffULL - first) return false;
  if (gStoreOpen && first < gStoreFirst + gStoreBlocks && gStoreFirst < first + blocks) return false;
  if (gLogOpen && first < gLogFirst + gLogBlocks && gLogFirst < first + blocks) return false;
  gAuxFirst = first;
  gAuxBlocks = blocks;
  gAuxOpen = true;
  return true;
}

static bool hostStoreOpen (uint64_t first, uint64_t blocks)
{
  if (gStoreOpen || !blocks || first > 0xffffffffULL || blocks > 0xffffffffULL - first) return false;
  if (gLogOpen && first < gLogFirst + gLogBlocks && gLogFirst < first + blocks) return false;
  if (gAuxOpen && first < gAuxFirst + gAuxBlocks && gAuxFirst < first + blocks) return false;
  gStoreFirst = first;
  gStoreBlocks = blocks;
  gStoreOpen = true;
  return true;
}

// WRITE(10) of `blocks` 4096-byte blocks from src to lba on LUN 0; the range must lie inside one open window.
static IOReturn hostWrite4k (uint8_t lun, uint64_t lba, uint32_t blocks, const void *src, bool fua = false)
{
  if (!src || !blocks || blocks > kDataMax / 4096 || lun != 0 || !hostInWindow (lba, blocks)) {
    return kIOReturnBadArgument;
  }
  if (!gHost.lock) return kIOReturnNotReady;
  IOLockLock (gHost.lock);
  if (!gHost.ready || gHost.poisoned) {
    IOLockUnlock (gHost.lock);
    return kIOReturnNotReady;
  }
  gRootDiagnostic.lba = lba;
  gHostDataDirty = true;
  memcpy (gHost.virt + kDataOffset, src, blocks * 4096U);
  uint8_t cdb[10] = { 0x2a, uint8_t (fua ? 0x08 : 0), uint8_t (lba >> 24), uint8_t (lba >> 16), uint8_t (lba >> 8), uint8_t (lba),
                      0, uint8_t (blocks >> 8), uint8_t (blocks), 0 };
  uint32_t scsi = 0;
  IOReturn status = hostScsiDir (0, cdb, 10, 1, blocks * 4096U, 2000000, &scsi);
  if (gHostDataDirty && !gHost.poisoned) {
    cacheCivac (gHost.virt + kDataOffset, blocks * 4096U);
    gHostDataDirty = false;
  }
  IOLockUnlock (gHost.lock);
  return status;
}

// SYNCHRONIZE CACHE(10) for the whole LUN: everything written so far is on the medium when this returns.
static IOReturn hostSyncCache (void)
{
  if (!gHost.lock || (!gStoreOpen && !gLogOpen)) return kIOReturnNotReady;
  IOLockLock (gHost.lock);
  if (!gHost.ready || gHost.poisoned) {
    IOLockUnlock (gHost.lock);
    return kIOReturnNotReady;
  }
  uint8_t cdb[10] = { 0x35 };
  uint32_t scsi = 0;
  IOReturn status = hostScsiDir (0, cdb, 10, 0, 0, 10000000, &scsi);
  IOLockUnlock (gHost.lock);
  return status;
}

