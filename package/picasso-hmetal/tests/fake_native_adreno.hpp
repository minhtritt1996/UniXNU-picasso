// An in-process stand-in for Picasso's NativeAdreno ABI v2 user client behind the IOKit shim.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "hakios-metal/fake_gpu.hpp"

namespace fakena {

struct Counts {
    uint32_t allocs = 0, imports = 0, maps = 0, frees = 0, submits = 0, waits = 0, cpuMaps = 0, queuesMade = 0;
    uint32_t cleans = 0, invalidates = 0, unsupported = 0;
    uint32_t lastMapOptions = 0;
    uint64_t lastSubmitIova = 0, lastSubmitBytes = 0;
};

void install(hakios::metal::FakeGpu* fake);
void uninstall(hakios::metal::FakeGpu* fake = nullptr);
Counts counts();
uint64_t windowStart();
uint64_t windowSize();

// Toggle NativeAdrenoParamsOwnedCoherent reported by Query (reset on install).
void setOwnedCoherent(bool on);

struct Surface {
    uint32_t id, width, height, rowBytes, pixelFormat;
    std::vector<uint8_t>* storage;
    uint8_t* base;
    size_t allocSize;
};
uint8_t* addSurface(uint32_t id, uint32_t width, uint32_t height, uint32_t rowBytes, uint32_t pixelFormat);
void removeSurfaces();
void setSurfaceSeed(uint32_t id, uint32_t seed);
int surfaceRefs(uint32_t id);

std::vector<uint8_t> gpuViewOfImport(const void* address, size_t bytes);

}  // namespace fakena

std::unique_ptr<hakios::metal::Transport> hmetalViaNativeAdreno(std::unique_ptr<hakios::metal::FakeGpu> fake);
