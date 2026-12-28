// CPU-side Alpha device bring-up for the E3 headless asset trace.
#include "host.hpp"
#include "log.hpp"
#include "roadrage_e3.hpp"
#include "roadrage_e3_renderer.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace qilin::host {
namespace {

// Binary records contain the swap count, submitting guest return address,
// ring bounds and submitted range, followed by the command words in ring order.
void trace_submission(const rt::Context& c, uint32_t device, uint32_t put) {
    static const std::unique_ptr<std::FILE, decltype(&std::fclose)> trace([] {
        const char* path = std::getenv("QILIN_E3_GPU_TRACE");
        return path && *path ? std::fopen(path, "wb") : nullptr;
    }(), std::fclose);
    static const auto first_swap = [] {
        const char* value = std::getenv("QILIN_E3_GPU_TRACE_FIRST_SWAP");
        return value ? std::strtoul(value, nullptr, 10) : 0ul;
    }();
    constexpr uint64_t kTraceLimit = 64u * 1024 * 1024;
    static uint64_t total = 0;
    if (!trace || total >= kTraceLimit) return;
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t swap = rt::ld32(m, device + 0x26F0, 0);
    if (swap < first_swap) return;
    const uint32_t begin = rt::ld32(m, device + 0x10, 0);
    const uint32_t end = rt::ld32(m, device + 0x14, 0);
    uint32_t get = rt::ld32(m, device + 0x18, 0);
    if (!get) get = begin;
    if (get == put || begin >= end || end > c.mem_size ||
        get < begin || get >= end || put < begin || put >= end) return;
    const auto* bytes = c.mem;
    const uint32_t first = (put >= get ? put : end) - get;
    const uint32_t second = put >= get ? 0 : put - begin;
    const std::array header{swap, rt::ld32(m, c.esp, 0),
                            begin, end, get, put, first + second};
    if (total + sizeof header + first + second > kTraceLimit) {
        total = kTraceLimit;
        return;
    }
    std::fwrite(header.data(), sizeof header, 1, trace.get());
    std::fwrite(bytes + get, 1, first, trace.get());
    std::fwrite(bytes + begin, 1, second, trace.get());
    std::fflush(trace.get());
    total += sizeof header + first + second;
}

void complete_headless_commands(rt::Context& c, uint32_t device, bool submit) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t flags = rt::ld8(m, device + 0x0C, 0);
    const uint32_t put = rt::ld32(m, device + ((flags & 0x40) ? 0x50 : 0x00), 0);
    const uint32_t report = rt::ld32(m, device + 0x2C, 0);
    trace_submission(c, device, put);
    submit_roadrage_e3_commands(c, device, put, submit);
    // Keep the SDK's ring and fence bookkeeping, retiring commands and
    // swaps synchronously because no GPU consumes this headless ring.
    rt::st32(m, device + 0x18, put, 0);
    rt::st32(m, report, rt::ld32(m, device + 0x28, 0), 0);
    rt::st32(m, device + 0x20CC, rt::ld32(m, device + 0x26F0, 0), 0);
}

void initialize_headless_device(rt::Context& c) {
    constexpr uint32_t kCommandBytes = 0x80000, kKickoffBytes = 0x8000;
    constexpr uint32_t kOutOfMemory = 0x8007000E;
    const uint32_t device = c.ecx, presentation = arg(c, 0);
    const rt::Mem m{c.mem, c.mem_size};
    auto set = [&](uint32_t offset, uint32_t value) { rt::st32(m, device + offset, value, 0); };

    const uint32_t reports = contiguous(0x60, 0, 0x03FFAFFF, 0, 4);
    if (!reports) return ret(c, kOutOfMemory, 4);
    const uint32_t commands = contiguous(kCommandBytes + 0x2000, 0, 0x03FFB000, 0, 4);
    if (!commands) {
        virtual_memory().release(reports);
        return ret(c, kOutOfMemory, 4);
    }
    set(0x26F8, reports);
    set(0x2C, reports);
    set(0x2700, reports + 0x20);
    set(0x26FC, reports + 0x40);
    set(0x10, commands);
    set(0x14, commands + kCommandBytes);
    rt::st32(m, 0x005810DC, kCommandBytes, 0);
    rt::st32(m, 0x005810D8, kKickoffBytes, 0);
    call_guest(c, 0x005202C0, {});  // Alpha SDK's command-buffer bookkeeping
    set(0x08, rt::ld32(m, device + 0x08, 0) | 0x7FF);

    // The Alpha getter copies three 256-byte ramps from this storage.
    for (uint32_t i = 0; i < 0x300; ++i)
        rt::st8(m, device + 0x20D0 + i, static_cast<uint8_t>(i & 0xff), 0);

    qilin::log_out("qilin_run: E3 Direct3D is using a headless command buffer\n");
    c.ecx = device;
    call_guest(c, 0x0051CFA0, {presentation});  // Alpha SDK's framebuffer allocation
    if (c.eax & 0x80000000u) return ret(c, c.eax, 4);
    // Bind the allocated back buffer and optional depth surface before the
    // first Present saves and restores the current render target.
    const uint32_t depth = rt::ld32(m, device + 0x1DA8, 0) ? device + 0x1DAC : 0;
    call_guest(c, 0x005166F0, {device + 0x1D60, depth});
    initialize_roadrage_e3_renderer(c, device, presentation);
    // Restore the SDK's front-face convention and other render state defaults
    // that the original device sets after binding its first targets.
    call_guest(c, roadrage_e3::kD3dInitializeRenderState, {});
    ret(c, 0, 4);
}

}  // namespace

void register_roadrage_e3_d3d() {
    register_hle(roadrage_e3::kD3dInitializeDevice, "Alpha D3D headless device initialization", initialize_headless_device);
    register_hle(roadrage_e3::kD3dSubmitCommands, "Alpha D3D headless command submission", [](rt::Context& c) {
        complete_headless_commands(c, c.ecx, true);
        ret(c, 0, 0);
    });
    register_hle(roadrage_e3::kD3dWaitForCommands, "Alpha D3D headless command wait", [](rt::Context& c) {
        const rt::Mem m{c.mem, c.mem_size};
        if (arg(c, 0)) complete_headless_commands(c, rt::ld32(m, 0x0057E510, 0), false);
        ret(c, 0, 4);
    });
    // The lifted SetTile keeps the SDK's descriptors. These two routines
    // only synchronize and write hardware registers for those descriptors.
    register_hle(roadrage_e3::kD3dProgramTile, "Alpha GPU program tile", [](rt::Context& c) { ret(c, 1, 28); });
    register_hle(roadrage_e3::kD3dUnprogramTile, "Alpha GPU remove tile", [](rt::Context& c) { ret(c, 1, 8); });
}

}  // namespace qilin::host
