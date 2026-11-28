// SPDX-License-Identifier: BSD-2-Clause-Patent
enum : uint32_t {
  kUcdOffset = 4096,
  kRspOffset = 512,
  kPrdtOffset = 1024,
  kDataOffset = 8192,
  kDataMax = 1048576,
  /* One separately aligned task-management list follows the transfer data.
   * It is required because UTRLCLR only releases the host-side slot; a SCSI
   * command left inside the device makes later commands complete immediately
   * with TASK SET FULL (0x28) until UFS_ABORT_TASK/logical reset clears it. */
  kTmOffset = kDataOffset + kDataMax,
  kTmBytes = 4096,
  kDmaBytes = kTmOffset + kTmBytes,
};
