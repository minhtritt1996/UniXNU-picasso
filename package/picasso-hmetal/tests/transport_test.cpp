// picasso_native_adreno_transport.cpp against the in-process NativeAdreno ABI v2 service (fake_native_adreno.cpp)
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unistd.h>

#include <IOKit/IOKitLib.h>

#include "fake_native_adreno.hpp"
#include "hakios-metal/a6xx.hpp"
#include "hakios-metal/command.hpp"
#include "hakios-metal/fake_gpu.hpp"
#include "hakios-metal/pm4.hpp"
#include "picasso_native_adreno_transport.hpp"
#include "test.hpp"

using namespace hakios::metal;

namespace {

struct Rig {
    Rig() {
        fake = std::make_unique<FakeGpu>(*FakeGpu::defaultChip(), true);
        fakena::install(fake.get());
        std::string why;
        auto t = openNativeAdrenoGpu(&why);
        CHECK(t != nullptr);
        if (t == nullptr) std::printf("       %s\n", why.c_str());
        gpu = std::make_unique<Gpu>(std::move(t));
    }
    ~Rig() {
        gpu.reset();
        fakena::removeSurfaces();
        fakena::uninstall();
    }
    std::unique_ptr<FakeGpu> fake;
    std::unique_ptr<Gpu> gpu;
};

std::vector<uint32_t> memWrite(uint64_t dst, std::initializer_list<uint32_t> words) {
    pm4::Stream s;
    std::vector<uint32_t> w{uint32_t(dst), uint32_t(dst >> 32)};
    w.insert(w.end(), words);
    s.packet(pm4::kMemWrite, w.data(), uint32_t(w.size()));
    return s.words();
}

int run(Rig& r, Bo& ib, const std::vector<uint32_t>& words, const std::vector<BoUse>& uses, uint32_t* fence) {
    memcpy(ib.cpu(), words.data(), 4 * words.size());
    return r.gpu->submit(0, ib, 0, uint32_t(words.size()), uses, fence);
}

}  // namespace

TEST(transport_opens_and_answers_the_chip) {
    Rig r;
    CHECK_EQ(r.gpu->chipId(), FakeGpu::defaultChip()->chipId);
    CHECK(&a6xx::chip() == FakeGpu::defaultChip());
    uint64_t v = 0;
    CHECK_EQ(r.gpu->param(kParamGmemSize, &v), 0);
    CHECK_EQ(v, uint64_t(FakeGpu::defaultChip()->gmemBytes));
    CHECK_EQ(r.gpu->param(kParamMaxFreq, &v), 0);
    CHECK_EQ(v, 625000000ull);
    CHECK_EQ(r.gpu->param(kParamFaults, &v), 0);
    CHECK_EQ(v, 0ull);
    CHECK_EQ(r.gpu->param(kParamGpuId, &v), 0);
    CHECK_EQ(v, 0ull);
    CHECK_EQ(r.gpu->param(kParamHighestBankBit, &v), 0);
    CHECK_EQ(v, 14ull);
    CHECK(r.gpu->ubwc().fromDriver && r.gpu->ubwc().highestBankBit == 14);
    CHECK_EQ(r.gpu->ubwc().macrotileMode, FakeGpu::defaultChip()->macrotileMode);
    CHECK_EQ(r.gpu->param(0x55, &v), EINVAL);
}

TEST(transport_alloc_map_info_iova_inside_the_window) {
    Rig r;
    int e = 0;
    auto a = r.gpu->newBo(5000, 0, &e);
    auto b = r.gpu->newBo(4096, 0, &e);
    CHECK(a != nullptr && b != nullptr);
    CHECK(a->gpuAddress() >= fakena::windowStart() && a->gpuAddress() + a->size() <= fakena::windowStart() + fakena::windowSize());
    CHECK_EQ(a->gpuAddress() % 4096, 0ull);
    CHECK(b->gpuAddress() >= a->gpuAddress() + a->size());
    CHECK(a->cpu() != nullptr);
    static_cast<uint32_t*>(a->cpu())[3] = 0x12345678;
    auto m = r.fake->memory(a->gpuAddress() + 12, 4);
    CHECK(m.size() == 4 && m[0] == 0x78 && m[3] == 0x12);
    const auto c = fakena::counts();
    CHECK_EQ(c.allocs, 2u);
    CHECK_EQ(c.maps, 2u);
    CHECK_EQ(c.cpuMaps, 2u);
    CHECK_EQ(c.lastMapOptions, uint32_t(kIOMapAnywhere | kIOMapWriteCombineCache));
    const uint64_t at = b->gpuAddress();
    b.reset();
    CHECK_EQ(fakena::counts().frees, 1u);
    auto d = r.gpu->newBo(4096, 0, &e);
    CHECK(d != nullptr && d->gpuAddress() == at);
    auto big = r.gpu->newBo((256ull << 20) + 1, 0, &e);
    CHECK(big == nullptr && e == EINVAL);
}

TEST(transport_owned_coherent_maps_with_default_cache) {
    struct Reset { ~Reset() { fakena::setOwnedCoherent(false); } } reset;
    fakena::setOwnedCoherent(true);
    Rig r;
    int e = 0;
    auto a = r.gpu->newBo(4096, 0, &e);
    CHECK(a != nullptr);
    CHECK_EQ(fakena::counts().lastMapOptions, uint32_t(kIOMapAnywhere));
}

TEST(transport_submit_and_wait) {
    Rig r;
    int e = 0;
    auto ib = r.gpu->newBo(4096, 0, &e);
    auto dst = r.gpu->newBo(4096, 0, &e);
    uint32_t fence = 0;
    CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress() + 8, {0xcafe0001, 0xcafe0002}), {{dst.get(), true}}, &fence), 0);
    CHECK(fence != 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(static_cast<uint32_t*>(dst->cpu())[2], 0xcafe0001u);
    CHECK_EQ(static_cast<uint32_t*>(dst->cpu())[3], 0xcafe0002u);
    const auto c = fakena::counts();
    CHECK_EQ(c.submits, 1u);
    CHECK_EQ(c.lastSubmitIova, ib->gpuAddress());
    CHECK_EQ(c.lastSubmitBytes, 5ull * 4);
    CHECK_EQ(r.fake->stats().faults, 0u);
    uint32_t q = 0;
    CHECK_EQ(r.gpu->newQueue(0, &q), 0);
    CHECK(q != 0);
    CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress(), {7}), {}, &fence), 0);
    CHECK_EQ(r.gpu->wait(q, fence, 1000000000), 0);
    CHECK_EQ(r.gpu->wait(q + 5, fence, 1000000000), EINVAL);
    r.gpu->closeQueue(q);
}

TEST(transport_wait_times_out_on_a_paused_gpu) {
    Rig r;
    int e = 0;
    auto ib = r.gpu->newBo(4096, 0, &e);
    auto dst = r.gpu->newBo(4096, 0, &e);
    r.fake->pause();
    uint32_t fence = 0;
    CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress(), {1}), {}, &fence), 0);
    const int64_t before = r.gpu->transport().nowNs();
    CHECK_EQ(r.gpu->wait(0, fence, 20000000), ETIMEDOUT);
    CHECK(r.gpu->transport().nowNs() - before >= 15000000);
    r.fake->resume();
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
}

TEST(transport_cpu_prep_waits_for_the_bos_last_fence) {
    Rig r;
    int e = 0;
    auto ib = r.gpu->newBo(4096, 0, &e);
    auto dst = r.gpu->newBo(4096, 0, &e);
    auto other = r.gpu->newBo(4096, 0, &e);
    CHECK_EQ(r.gpu->cpuPrep(*dst, 1, 0), 0);
    r.fake->pause();
    uint32_t fence = 0;
    CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress(), {0xabcd}), {{dst.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->cpuPrep(*other, 1, 1000000), 0);
    CHECK_EQ(r.gpu->cpuPrep(*dst, 1, 10000000), ETIMEDOUT);
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        r.fake->resume();
    });
    CHECK_EQ(r.gpu->cpuPrep(*dst, 1, 2000000000), 0);
    later.join();
    CHECK_EQ(static_cast<uint32_t*>(dst->cpu())[0], 0xabcdu);
    r.gpu->cpuFini(*dst);
}

TEST(transport_surface_clean_skipped_by_seed) {
    if (getenv("HM_FLUSH") != nullptr) return;
    Rig r;
    const uint32_t id = 78, rowBytes = 256, w = 64, h = 16;
    uint8_t* pixels = fakena::addSurface(id, w, h, rowBytes, 0x42475241);
    fakena::setSurfaceSeed(id, 5);
    memset(pixels, 0x22, rowBytes * h);
    SurfaceInfo info;
    int e = 0;
    auto bo = r.gpu->surfaceBo(id, &info, &e);
    CHECK(bo != nullptr);
    if (bo == nullptr) return;
    auto ib = r.gpu->newBo(4096, 0, &e);
    uint32_t fence = 0;
    const auto c0 = fakena::counts();
    CHECK_EQ(run(r, *ib, memWrite(ib->gpuAddress() + 2048, {1}), {{bo.get(), false}}, &fence), 0);
    CHECK_EQ(fakena::counts().cleans, c0.cleans + 1);
    CHECK(fakena::gpuViewOfImport(pixels, 4)[0] == 0x22);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(run(r, *ib, memWrite(ib->gpuAddress() + 2048, {2}), {{bo.get(), false}}, &fence), 0);
    CHECK_EQ(fakena::counts().cleans, c0.cleans + 1);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    memset(pixels, 0x33, 4);
    fakena::setSurfaceSeed(id, 6);
    CHECK_EQ(run(r, *ib, memWrite(ib->gpuAddress() + 2048, {3}), {{bo.get(), false}}, &fence), 0);
    CHECK_EQ(fakena::counts().cleans, c0.cleans + 2);
    CHECK(fakena::gpuViewOfImport(pixels, 4)[0] == 0x33);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(run(r, *ib, memWrite(bo->gpuAddress() + 64, {0xfeedf00d}), {{bo.get(), true}}, &fence), 0);
    CHECK_EQ(fakena::counts().cleans, c0.cleans + 2);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(fakena::counts().invalidates, c0.invalidates + 1);
    uint32_t got = 0;
    memcpy(&got, pixels + 64, 4);
    CHECK_EQ(got, 0xfeedf00du);
    CHECK_EQ(run(r, *ib, memWrite(ib->gpuAddress() + 2048, {4}), {{bo.get(), false}}, &fence), 0);
    CHECK_EQ(fakena::counts().cleans, c0.cleans + 2);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    bo.reset();
}

TEST(transport_surface_import_cleans_and_invalidates) {
    Rig r;
    const uint32_t id = 77, rowBytes = 256, w = 64, h = 16;
    uint8_t* pixels = fakena::addSurface(id, w, h, rowBytes, 0x42475241);
    memset(pixels, 0x11, rowBytes * h);
    SurfaceInfo info;
    int e = 0;
    auto bo = r.gpu->surfaceBo(id, &info, &e);
    CHECK(bo != nullptr);
    if (bo == nullptr) return;
    CHECK_EQ(info.rowBytes, rowBytes);
    CHECK_EQ(info.width, w);
    CHECK_EQ(info.height, h);
    CHECK_EQ(info.pixelFormat, 0x42475241u);
    CHECK_EQ(info.planes, 1u);
    CHECK_EQ(info.offset, 0u);
    CHECK_EQ(info.size, 16384ull);
    CHECK(bo->cpu() == pixels);
    CHECK_EQ(fakena::counts().imports, 1u);
    CHECK_EQ(fakena::surfaceRefs(id), 1);
    SurfaceInfo again;
    auto bo2 = r.gpu->surfaceBo(id, &again, &e);
    CHECK(bo2 != nullptr && bo2->handle() == bo->handle());
    CHECK_EQ(fakena::counts().imports, 1u);
    r.gpu->disown(std::move(bo2));
    CHECK(fakena::gpuViewOfImport(pixels, 4)[0] == 0x00);
    auto ib = r.gpu->newBo(4096, 0, &e);
    uint32_t fence = 0;
    CHECK_EQ(run(r, *ib, memWrite(bo->gpuAddress() + 64, {0xdeadbeef}), {{bo.get(), true}}, &fence), 0);
    CHECK(fakena::counts().cleans >= 1);
    CHECK(fakena::gpuViewOfImport(pixels, 4)[0] == 0x11);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK(fakena::counts().invalidates >= 1);
    uint32_t got = 0;
    memcpy(&got, pixels + 64, 4);
    CHECK_EQ(got, 0xdeadbeefu);
    CHECK_EQ(pixels[0], 0x11);
    const auto before = fakena::counts();
    CHECK_EQ(run(r, *ib, memWrite(ib->gpuAddress() + 2048, {1}), {{bo.get(), false}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(fakena::counts().cleans, before.cleans + 1);
    CHECK_EQ(fakena::counts().invalidates, before.invalidates);
    auto none = r.gpu->surfaceBo(999, &again, &e);
    CHECK(none == nullptr && e == ENOENT);
    bo.reset();
    CHECK_EQ(fakena::surfaceRefs(id), 0);
}

TEST(transport_userptr_is_an_import) {
    Rig r;
    alignas(16384) static uint8_t mine[16384];
    nativeadreno::UserMemory u{uint64_t(uintptr_t(mine)), sizeof(mine), 0, 0};
    CHECK_EQ(r.gpu->transport().call(nativeadreno::kUserMemory, &u, sizeof(u)), 0);
    CHECK(u.handle != 0);
    MsmGemInfo i{u.handle, kInfoGetIova, 0, 0, 0};
    CHECK_EQ(r.gpu->transport().call(kGemInfo, &i, sizeof(i)), 0);
    CHECK(i.value >= fakena::windowStart());
    CHECK(r.gpu->transport().map(u.handle, sizeof(mine)) == mine);
    nativeadreno::UserMemory odd{uint64_t(uintptr_t(mine)) + 8, 4096, 0, 0};
    CHECK_EQ(r.gpu->transport().call(nativeadreno::kUserMemory, &odd, sizeof(odd)), EINVAL);
    DrmGemClose c{u.handle, 0};
    CHECK_EQ(r.gpu->transport().call(kGemClose, &c, sizeof(c)), 0);
    CHECK_EQ(r.gpu->transport().call(kGemClose, &c, sizeof(c)), ENOENT);
}

TEST(transport_unknown_request_is_enosys) {
    Rig r;
    uint32_t junk[4] = {};
    CHECK_EQ(r.gpu->transport().call(0x7f, junk, sizeof(junk)), ENOSYS);
    CHECK_EQ(r.gpu->transport().call(0x48, junk, sizeof(junk)), ENOSYS);
    CHECK_EQ(r.gpu->transport().call(kGemNew, junk, 3), EINVAL);
}

TEST(transport_runs_the_cores_blits) {
    Rig r;
    std::string why;
    auto queue = CommandQueue::make(*r.gpu, &why);
    CHECK(queue != nullptr);
    auto a = newBuffer(*r.gpu, 65536, &why);
    auto b = newBuffer(*r.gpu, 65536, &why);
    for (uint32_t i = 0; i < 16384; i++) static_cast<uint32_t*>(a->contents())[i] = 0x10000000 + i;
    auto cb = queue->commandBuffer();
    CHECK(cb->fill(*b, 0, 65536, 0xee));
    CHECK(cb->copy(*a, 4096, *b, 8192, 20000));
    cb->commit();
    cb->waitUntilCompleted();
    CHECK(cb->status() == CommandBuffer::kCompleted);
    if (cb->status() != CommandBuffer::kCompleted) std::printf("       %s | %s\n", cb->error().c_str(), r.fake->stats().lastFault.c_str());
    const auto* got = static_cast<const uint8_t*>(b->contents());
    CHECK(got[0] == 0xee && got[8191] == 0xee && got[8192 + 20000] == 0xee);
    CHECK(memcmp(got + 8192, static_cast<const uint8_t*>(a->contents()) + 4096, 20000) == 0);
    CHECK_EQ(r.fake->stats().faults, 0u);
}

TEST(transport_flush_after_lazy_leaves_the_display_surfaces_invalidate_for_the_cpu) {
    setenv("HM_FLUSH_AFTER_SURF", "64x16", 1);
    struct Back { ~Back() { unsetenv("HM_FLUSH_AFTER"); unsetenv("HM_FLUSH_AFTER_SURF"); } } back;
    Rig r;
    uint8_t* disp = fakena::addSurface(91, 64, 16, 256, 0x42475241);
    uint8_t* other = fakena::addSurface(92, 32, 16, 128, 0x42475241);
    memset(disp, 0x11, 256 * 16);
    memset(other, 0x22, 128 * 16);
    fakena::setSurfaceSeed(91, 5);
    fakena::setSurfaceSeed(92, 5);
    SurfaceInfo info;
    int e = 0;
    auto d = r.gpu->surfaceBo(91, &info, &e);
    auto o = r.gpu->surfaceBo(92, &info, &e);
    auto ib = r.gpu->newBo(4096, 0, &e);
    CHECK(d != nullptr && o != nullptr && ib != nullptr);
    if (d == nullptr || o == nullptr || ib == nullptr) return;
    uint32_t fence = 0;
    auto word = [](const uint8_t* p) { uint32_t v = 0; memcpy(&v, p, 4); return v; };
    CHECK_EQ(run(r, *ib, memWrite(d->gpuAddress() + 64, {0xa1}), {{d.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(word(disp + 64), 0xa1u);
    setenv("HM_FLUSH_AFTER", "lazy", 1);
    auto c0 = fakena::counts();
    CHECK_EQ(run(r, *ib, memWrite(d->gpuAddress() + 128, {0xb2}), {{d.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(fakena::counts().invalidates, c0.invalidates);
    CHECK_EQ(run(r, *ib, memWrite(o->gpuAddress() + 64, {0xc3}), {{o.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK_EQ(fakena::counts().invalidates, c0.invalidates + 1);
    CHECK_EQ(word(other + 64), 0xc3u);
    CHECK(word(disp + 128) != 0xb2u);
    CHECK_EQ(r.gpu->cpuAccess(d->handle(), 0), 0);
    CHECK_EQ(fakena::counts().invalidates, c0.invalidates + 2);
    CHECK_EQ(word(disp + 128), 0xb2u);
    CHECK_EQ(r.gpu->cpuAccess(d->handle(), 0), 0);
    CHECK_EQ(fakena::counts().invalidates, c0.invalidates + 2);
    CHECK_EQ(run(r, *ib, memWrite(d->gpuAddress() + 192, {0xd4}), {{d.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK(word(disp + 192) != 0xd4u);
    CHECK_EQ(r.gpu->cpuAccess(0, 91), 0);
    CHECK_EQ(word(disp + 192), 0xd4u);
    CHECK_EQ(r.gpu->cpuAccess(0, 4242), ENOENT);
    CHECK_EQ(run(r, *ib, memWrite(d->gpuAddress() + 320, {0xf6}), {{d.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
    CHECK(word(disp + 320) != 0xf6u);
    d.reset();
    CHECK_EQ(word(disp + 320), 0xf6u);
    o.reset();
}

namespace {
std::vector<std::pair<uint32_t, std::vector<uint8_t>>> readRd(const std::string& path) {
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> out;
    FILE* f = fopen(path.c_str(), "rb");
    if (f == nullptr) return out;
    uint32_t h[2];
    while (fread(h, 4, 2, f) == 2) {
        std::vector<uint8_t> d(h[1]);
        if (h[1] != 0 && fread(d.data(), 1, h[1], f) != h[1]) break;
        out.emplace_back(h[0], std::move(d));
    }
    fclose(f);
    return out;
}
std::string rdDir() {
    char t[] = "/tmp/hm-rd-XXXXXX";
    const char* d = mkdtemp(t);
    return d != nullptr ? d : "";
}
}  // namespace

TEST(transport_rd_dump_is_off_by_default) {
    unsetenv("HM_RD_DUMP");
    Rig r;
    int e = 0;
    auto ib = r.gpu->newBo(4096, 0, &e);
    auto dst = r.gpu->newBo(4096, 0, &e);
    uint32_t fence = 0;
    CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress(), {1}), {{dst.get(), true}}, &fence), 0);
    CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
}

TEST(transport_rd_dump_trigger_writes_rd_files) {
    const std::string dir = rdDir();
    CHECK(!dir.empty());
    setenv("HM_RD_DUMP", dir.c_str(), 1);
    setenv("HM_RD_DUMP_START", "0", 1);
    {
        Rig r;
        int e = 0;
        auto ib = r.gpu->newBo(4096, 0, &e);
        auto dst = r.gpu->newBo(8192, 0, &e);
        uint32_t fence = 0;
        CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress(), {1}), {{dst.get(), true}}, &fence), 0);
        const std::string trig = dir + "/hm_" + program_invocation_short_name + "_" + std::to_string(getpid()) + ".trigger";
        CHECK(access(trig.c_str(), W_OK) == 0);
        const std::string first = dir + "/hm_" + program_invocation_short_name + "_" + std::to_string(getpid()) + "_submit00000.rd";
        CHECK(access(first.c_str(), F_OK) != 0);
        FILE* t = fopen(trig.c_str(), "w");
        CHECK(t != nullptr);
        fputs("1\n", t);
        fclose(t);
        CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress() + 8, {0xcafe0001, 0xcafe0002}), {{dst.get(), true}}, &fence), 0);
        CHECK_EQ(run(r, *ib, memWrite(dst->gpuAddress(), {3}), {{dst.get(), true}}, &fence), 0);
        CHECK_EQ(r.gpu->wait(0, fence, 1000000000), 0);
        const std::string second = dir + "/hm_" + program_invocation_short_name + "_" + std::to_string(getpid()) + "_submit00001.rd";
        CHECK(access(second.c_str(), F_OK) != 0);
        auto s = readRd(first);
        CHECK(s.size() >= 5);
        if (s.size() >= 5) {
            CHECK_EQ(s[0].first, 2u);
            CHECK_EQ(s[1].first, 13u);
            uint32_t id = 0;
            memcpy(&id, s[1].second.data(), 4);
            const uint32_t c = r.gpu->chipId();
            CHECK_EQ(id, ((c >> 24) & 0xff) * 100 + ((c >> 16) & 0xff) * 10 + ((c >> 8) & 0xff));
            bool sawIb = false, sawDst = false;
            for (size_t i = 2; i + 1 < s.size(); i++) {
                if (s[i].first != 3u || s[i + 1].first != 12u) continue;
                uint32_t a[3];
                memcpy(a, s[i].second.data(), 12);
                const uint64_t iova = a[0] | uint64_t(a[2]) << 32;
                if (iova == ib->gpuAddress()) {
                    sawIb = true;
                    auto w = memWrite(dst->gpuAddress() + 8, {0xcafe0001, 0xcafe0002});
                    CHECK(s[i + 1].second.size() == ib->size() && memcmp(s[i + 1].second.data(), w.data(), 4 * w.size()) == 0);
                }
                if (iova == dst->gpuAddress()) sawDst = a[1] == dst->size();
            }
            CHECK(sawIb && sawDst);
            CHECK_EQ(s.back().first, 6u);
            uint32_t a[3];
            memcpy(a, s.back().second.data(), 12);
            CHECK_EQ(a[0] | uint64_t(a[2]) << 32, ib->gpuAddress());
            CHECK_EQ(a[1], 5u);
        }
    }
    unsetenv("HM_RD_DUMP");
    unsetenv("HM_RD_DUMP_START");
}
