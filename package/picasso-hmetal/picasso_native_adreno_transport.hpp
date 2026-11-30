// hakios-metal's Transport (the msm DRM requests of hakios's HakiosGPU) on top of Picasso's NativeAdreno ABI v2
// (drivers/NativeAdreno/NativeAdrenoABI.h).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "hakios-metal/gpu.hpp"

namespace hakios::metal {

// The GPU through Picasso's kernel (IOAcceleratorES, NativeAdreno ABI v2). nullptr with *why when there is no such
// service, it will not open, or it answers another ABI version.
std::unique_ptr<Transport> openNativeAdrenoGpu(std::string* why);

// The same over a connection already open (tests: an in-process fake service through the IOKit shim). The transport
// owns the connection and closes it.
std::unique_ptr<Transport> nativeAdrenoTransportOn(unsigned int connection, std::string* why);

namespace nativeadreno {
// The request upstream sends for a userptr buffer (hakios.gpu.cpp kHakiosUserMemory): the caller's own whole pages.
constexpr uint32_t kUserMemory = 0x7d;
struct UserMemory { uint64_t address, size; uint32_t handle, flags; };
static_assert(sizeof(UserMemory) == 24, "hakios.gpu.cpp struct hakios_user_memory");

// Fallback max frequency for GET_PARAM MAX_FREQ (Picasso A620 top OPP).
constexpr uint64_t kMaxFrequencyHz = 625000000;

// Test hook: called with every range the transport cleans/invalidates (BEFORE: before a submission; else after a
// fence). On arm64 the dc civac is done as well; elsewhere only the hook runs.
extern void (*gCacheHook)(const void* address, size_t bytes, bool beforeSubmit);
}  // namespace nativeadreno

}  // namespace hakios::metal
