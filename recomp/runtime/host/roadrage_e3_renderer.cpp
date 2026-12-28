// XDK 3521 emits Kelvin methods directly into an ordinary ring in guest RAM.
#include "roadrage_e3_renderer.hpp"

#include "gfx.hpp"
#include "host.hpp"
#include "log.hpp"
#include "nv2a_shaders.hpp"
#include "roadrage_e3.hpp"
#include "sched.hpp"
#include "start_up.hpp"
#include "strf.hpp"
#include "texture.hpp"
#include "texture_packs.hpp"
#include "window.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

namespace qilin::host {
namespace {

using Vec4 = std::array<float, 4>;
using namespace gfx;
using namespace gfx::nv2a;

D3dConfig g_config;
std::atomic<bool> g_homer_loaded{false};
std::atomic<bool> g_frame_limit_reached{false};

struct AlphaCheats {
    std::atomic<bool> maps{false}, characters{false}, freeze{false}, noclip{false}, extend{false};
    std::atomic<bool> reported_contact{false};
};

AlphaCheats g_cheats;
constexpr uint32_t kRaceTimer = 0x00575F54, kLocationSetting = 0x005761C4;
constexpr uint32_t kMapCount = 5, kDefaultMapCount = 2;
constexpr uint32_t kExtraTimeMs = 30000;
thread_local uint32_t g_location_list = 0, g_selected_location = 0;
thread_local uint32_t g_suppressed_contact = 0;
thread_local uint8_t g_contact_enabled = 0;

bool race_timer_active(const rt::Mem& mem) {
    return rt::ld8(mem, kRaceTimer + 4, 0) == 1 && rt::ld8(mem, kRaceTimer + 5, 0) != 0 &&
           rt::ld32(mem, kRaceTimer + 8, 0) != 0;
}

void show_cheat_menu(const rt::Context& c) {
    enum Button { Close, Maps, Characters, Extend, Freeze, Noclip };
    const rt::Mem mem{c.mem, c.mem_size};
    std::vector<SDL_MessageBoxButtonData> buttons{
        {0, Maps, g_cheats.maps ? "Maps: on" : "Unlock maps"},
        {0, Characters, g_cheats.characters ? "Cast: on" : "Unlock cast"},
    };
    if (race_timer_active(mem)) buttons.push_back({0, Extend, "Add 30 seconds"});
    buttons.push_back({0, Freeze, g_cheats.freeze ? "Resume timer" : "Freeze timer"});
    buttons.push_back({0, Noclip, g_cheats.noclip ? "No clip: on" : "No clip: off"});
    buttons.push_back({SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, Close, "Close"});
    const SDL_MessageBoxData menu{SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT, g_config.window->sdl(),
        "E3 Cheats", "Settings apply to this session. Reopen character or map selection after changing unlocks.",
        int(buttons.size()), buttons.data(), nullptr};
    int choice = -1;
    if (!SDL_ShowMessageBox(&menu, &choice)) {
        qilin::log_error("qilin: could not open the Alpha cheat menu: %s\n", SDL_GetError());
        return;
    }
    switch (choice) {
        case Maps:
            g_cheats.maps = !g_cheats.maps.load();
            qilin::log_out("qilin_run: Alpha cheat unlock maps %s\n", g_cheats.maps ? "on" : "off");
            break;
        case Characters:
            g_cheats.characters = !g_cheats.characters.load();
            qilin::log_out("qilin_run: Alpha cheat unlock characters %s\n", g_cheats.characters ? "on" : "off");
            break;
        case Extend: g_cheats.extend = true; break;
        case Freeze:
            g_cheats.freeze = !g_cheats.freeze.load();
            qilin::log_out("qilin_run: Alpha cheat freeze timer %s\n", g_cheats.freeze ? "on" : "off");
            break;
        case Noclip:
            g_cheats.noclip = !g_cheats.noclip.load();
            g_cheats.reported_contact = false;
            qilin::log_out("qilin_run: Alpha cheat no clip %s\n", g_cheats.noclip ? "on" : "off");
            break;
    }
}

bool player_contact_side(const rt::Mem& mem, uint32_t contact, uint32_t side) {
    const uint32_t body = rt::ld32(mem, contact + side * 4, 0);
    if (!body || uint64_t(body) + 0x40 > mem.size || rt::ld32(mem, body + 0x3C, 0) != 1) return false;
    const uint32_t shape = rt::ld32(mem, contact + 0x1C + side * 4, 0);
    if (!shape || uint64_t(shape) + 0x14 > mem.size) return false;
    const uint32_t owner = rt::ld32(mem, shape + 0x10, 0);
    if (!owner || uint64_t(owner) + 12 > mem.size) return false;
    // For type-one contacts the solver obtains the human player's vehicle
    // from its shape owner. Check the Vehicle vtable before using that link.
    const uint32_t vehicle = rt::ld32(mem, owner + 8, 0);
    return vehicle && uint64_t(vehicle) + 4 <= mem.size && rt::ld32(mem, vehicle, 0) == 0x0053C440;
}

constexpr uint32_t kGuestAddress = 0x03FFFFFF;
constexpr uint32_t kSurfaceColor = 0x0210, kViewportOffset = 0x0A20, kComposite = 0x0680;
constexpr uint32_t kViewportScale = 0x0AF0;
constexpr uint8_t kViewportScaleConstant = 58, kViewportOffsetConstant = 59;
constexpr uint32_t kVertexOffset = 0x1720, kVertexFormat = 0x1760;
constexpr uint32_t kBeginEnd = 0x17FC, kIndex16 = 0x1800, kIndex32 = 0x1808, kDrawArrays = 0x1810, kInlineArray = 0x1818;
constexpr uint32_t kColorMask = 0x0358, kAllColorChannels = 0x01010101;

struct CachedTexture {
    uint32_t id = 0;
    uint32_t last_frame = 0;
    uint8_t dims = 0;
    float uscale = 1, vscale = 1;
    uint64_t content = 0;
};

struct AlphaRenderer {
    std::unique_ptr<Renderer> renderer;
    std::array<uint32_t, 0x2000 / 4> registers{};
    std::array<uint32_t, 136 * 4> program_words{};
    std::array<float, kVsUniformVec4s * 4> vertex_uniforms{};
    std::unordered_map<uint64_t, std::vector<uint32_t>> vertex_shaders, fragment_shaders;
    std::map<std::array<uint32_t, 4>, CachedTexture> textures;
    std::unordered_map<uint32_t, uint32_t> targets;
    std::vector<uint32_t> indices, inline_words;
    uint32_t primitive = 0, back = 0, frame = 0, swap = 0, draws = 0, indexed_draws = 0;
    uint32_t program_write = 0, constant_write = 0;
    bool indexed = false;
    bool captured_homer = false;

    uint32_t word(uint32_t method) const { return registers.at(method / 4); }
    float scalar(uint32_t method) const { return std::bit_cast<float>(word(method)); }
    Vec4 vector(uint32_t method) const {
        return {scalar(method), scalar(method + 4), scalar(method + 8), scalar(method + 12)};
    }
    uint32_t width() const { return renderer->config().width; }
    uint32_t height() const { return renderer->config().height; }
};

std::unique_ptr<AlphaRenderer> g_alpha;

Vec4 argb(uint32_t value) {
    return {float((value >> 16) & 255u) / 255, float((value >> 8) & 255u) / 255,
            float(value & 255u) / 255, float(value >> 24) / 255};
}

uint32_t vertex_bytes(uint32_t format) {
    const uint32_t count = (format >> 4) & 15;
    switch (format & 15) {
        case 0: case 4: return count;
        case 1: case 5: return count * 2;
        case 2: return (count == 7 ? 3 : count) * 4;
        case 6: return 4;
        default: return 0;
    }
}

bool read_vertex(const rt::Mem& mem, uint64_t address, uint32_t format, Vec4& result) {
    const uint32_t type = format & 15, size = vertex_bytes(format);
    uint32_t count = (format >> 4) & 15;
    if (!size || (count > 4 && !(type == 2 && count == 7)) || address + size > mem.size) return false;
    const uint8_t* bytes = mem.base + address;
    result = {0, 0, 0, 1};
    if (type == 0 && count == 4) {
        uint32_t packed;
        std::memcpy(&packed, bytes, 4);
        result = argb(packed);
        return true;
    }
    if (type == 6) {
        uint32_t packed;
        std::memcpy(&packed, bytes, 4);
        const auto x = static_cast<int32_t>((packed & 0x7FF) << 21) >> 21;
        const auto y = static_cast<int32_t>(((packed >> 11) & 0x7FF) << 21) >> 21;
        const auto z = static_cast<int32_t>(packed) >> 22;
        result = {std::max(-1.0f, float(x) / 1023), std::max(-1.0f, float(y) / 1023),
                  std::max(-1.0f, float(z) / 511), 1};
        return true;
    }
    const bool homogeneous = type == 2 && count == 7;
    if (homogeneous) count = 3;
    for (uint32_t component = 0; component < count; ++component) {
        const uint32_t destination = homogeneous && component == 2 ? 3 : component;
        if (type == 2) std::memcpy(&result[destination], bytes + component * 4, 4);
        else if (type == 1 || type == 5) {
            int16_t value;
            std::memcpy(&value, bytes + component * 2, 2);
            result[destination] = type == 5 ? std::max(-1.0f, float(value) / 32767) : float(value);
        } else result[destination] = float(bytes[component]) / 255;
    }
    return true;
}

Vec4 fixed_position(const AlphaRenderer& gpu, const Vec4& position) {
    Vec4 clip{};
    for (uint32_t row = 0; row != 4; ++row) {
        const Vec4 matrix = gpu.vector(kComposite + row * 16);
        for (uint32_t col = 0; col != 4; ++col) clip[row] += matrix[col] * position[col];
    }
    const Vec4 offset = gpu.vector(kViewportOffset);
    if (!clip[3]) return {0, 0, 0, 1};
    return {clip[0] / clip[3] + offset[0], clip[1] / clip[3] + offset[1],
            clip[2] / clip[3] + offset[2], clip[3]};
}

Vec4 directional_diffuse(const AlphaRenderer& gpu, const Vec4& normal) {
    Vec4 transformed{};
    for (uint32_t row = 0; row < 3; ++row) {
        const Vec4 matrix = gpu.vector(0x0580 + row * 16);
        for (uint32_t col = 0; col < 3; ++col) transformed[row] += matrix[col] * normal[col];
    }
    if (gpu.word(0x03A4)) {
        const float length = std::hypot(transformed[0], transformed[1], transformed[2]);
        if (length) for (float& component : transformed) component /= length;
    }
    Vec4 color = gpu.vector(0x0A10);
    const Vec4 emission = gpu.vector(0x03A8);
    for (uint32_t channel = 0; channel < 3; ++channel) color[channel] += emission[channel];
    color[3] = gpu.scalar(0x03B4);
    const uint32_t lights = gpu.word(0x03BC);
    for (uint32_t light = 0; light < 8; ++light) {
        if (((lights >> (2 * light)) & 3u) != 1) continue;
        const uint32_t base = 0x1000 + 0x80 * light;
        const Vec4 direction = gpu.vector(base + 0x34);
        const Vec4 ambient = gpu.vector(base), diffuse = gpu.vector(base + 12);
        const float cosine = std::max(0.0f, direction[0] * transformed[0] +
                                             direction[1] * transformed[1] + direction[2] * transformed[2]);
        for (uint32_t channel = 0; channel < 3; ++channel) color[channel] += ambient[channel] + cosine * diffuse[channel];
    }
    return color;
}

vsh::Program fixed_shader() {
    vsh::Program result;
    const auto move = [&](uint8_t input, vsh::Output output) {
        vsh::Instruction instruction;
        instruction.mac = vsh::Mac::Mov;
        instruction.a.kind = vsh::Src::Input;
        instruction.a.index = input;
        instruction.out_address = output;
        instruction.out_mask = 15;
        result.code.push_back(instruction);
    };
    move(0, vsh::kPos);
    move(3, vsh::kD0);
    move(4, vsh::kD1);
    for (uint8_t stage = 0; stage < 4; ++stage) move(9 + stage, vsh::Output(vsh::kT0 + stage));
    result.code.back().final = true;
    return result;
}

CachedTexture texture_at(AlphaRenderer& gpu, const rt::Mem& mem, uint32_t stage) {
    const uint32_t base = 0x1B00 + stage * 0x40, control = gpu.word(base + 12);
    if (!(control & 0x40000000)) return {};
    const uint32_t data = gpu.word(base) & kGuestAddress;
    const uint32_t format = gpu.word(base + 4), image = gpu.word(base + 28);
    const uint32_t pitch = gpu.word(base + 16) >> 16, palette = gpu.word(base + 32) & kGuestAddress & ~63u;
    uint32_t size = 0;
    const uint32_t width = image >> 16, height = image & 0xFFFF;
    if (pitch >= 64 && width && height && !(pitch & 63) && width <= 4096 && height <= 4096)
        size = (pitch / 64 - 1) << 24 | (height - 1) << 12 | (width - 1);
    TextureShape shape;
    std::string error;
    if (!texture_shape(format, size, &shape, &error)) return {};
    const float uscale = shape.linear ? 1.0f / float(shape.width) : 1.0f;
    const float vscale = shape.linear ? 1.0f / float(shape.height) : 1.0f;
    if (const auto target = gpu.targets.find(data); target != gpu.targets.end())
        return {target->second, gpu.frame, 2, uscale, vscale};
    if (!data || uint64_t(data) + shape.bytes > mem.size || (shape.palettized && (!palette || uint64_t(palette) + 1024 > mem.size)))
        return {};
    auto& cached = gpu.textures[{data, format, size, shape.palettized ? palette : 0u}];
    if (cached.id && cached.last_frame == gpu.frame) return cached;
    const auto* pixels = mem.base + data;
    const auto* colors = shape.palettized ? mem.base + palette : nullptr;
    const uint64_t content = pack_bytes_hash(pixels, shape.bytes) ^
                             (colors ? pack_bytes_hash(colors, 1024) : 0);
    if (!cached.id || cached.content != content) {
        TextureData texture = shape.compressed && gpu.renderer->takes_blocks() ? texture_blocks(shape, pixels)
            : decode_texture(shape, pixels, colors);
        if (!texture.has_complete_data()) return {};
        if (cached.id && !gpu.renderer->update_texture(cached.id, texture)) {
            gpu.renderer->destroy_texture(cached.id);
            cached.id = 0;
        }
        if (!cached.id) cached.id = gpu.renderer->create_texture(texture);
        cached = {cached.id, gpu.frame, static_cast<uint8_t>(texture.dims()), uscale, vscale, content};
    }
    cached.last_frame = gpu.frame;
    return cached;
}

void select_target(AlphaRenderer& gpu) {
    const uint32_t address = gpu.word(kSurfaceColor) & kGuestAddress;
    if (address == gpu.back || !address) {
        gpu.renderer->set_render_target(0, Renderer::kDeviceDepth);
        return;
    }
    auto& target = gpu.targets[address];
    if (!target) target = gpu.renderer->create_render_target(gpu.width(), gpu.height());
    gpu.renderer->set_render_target(target, 0);
}

BlendFactor blend_factor(uint32_t value) {
    constexpr std::array legacy{BlendFactor::SrcColor, BlendFactor::OneMinusSrcColor, BlendFactor::SrcAlpha,
        BlendFactor::OneMinusSrcAlpha, BlendFactor::DstAlpha, BlendFactor::OneMinusDstAlpha,
        BlendFactor::DstColor, BlendFactor::OneMinusDstColor, BlendFactor::SrcAlphaSaturate};
    if (value >= 0x300 && value <= 0x308) return legacy[value - 0x300];
    return value ? BlendFactor::One : BlendFactor::Zero;
}

StencilOp stencil_op(uint32_t value) {
    switch (value) {
        case 0: return StencilOp::Zero;
        case 0x1E01: return StencilOp::Replace;
        case 0x1E02: return StencilOp::IncrementClamp;
        case 0x1E03: return StencilOp::DecrementClamp;
        case 0x150A: return StencilOp::Invert;
        case 0x8507: return StencilOp::IncrementWrap;
        case 0x8508: return StencilOp::DecrementWrap;
        default: return StencilOp::Keep;
    }
}

void submit_draw(AlphaRenderer& gpu, const rt::Mem& mem) {
    // A pair of frame numbers keeps the intro and gameplay state comparable
    // without recording the entire push buffer between them.
    static const auto trace_frames = [] {
        std::array<unsigned long, 2> frames{};
        const char* value = std::getenv("QILIN_E3_MATERIAL_FRAME");
        if (value) {
            char* end = nullptr;
            frames[0] = std::strtoul(value, &end, 10);
            if (*end == ',') frames[1] = std::strtoul(end + 1, nullptr, 10);
        }
        return frames;
    }();
    const uint32_t trace_frame = gpu.frame + 1;
    const bool tracing = trace_frame == trace_frames[0] || trace_frame == trace_frames[1];
    const bool inlined = !gpu.inline_words.empty();
    uint32_t inline_stride = 0;
    if (inlined) {
        for (uint32_t attr = 0; attr < 16; ++attr)
            inline_stride += (vertex_bytes(gpu.word(kVertexFormat + attr * 4)) + 3u) & ~3u;
        const size_t bytes = gpu.inline_words.size() * 4;
        if (!inline_stride || (bytes % inline_stride)) return;
        gpu.indices.resize(bytes / inline_stride);
        for (uint32_t index = 0; index < gpu.indices.size(); ++index) gpu.indices[index] = index;
    }
    if (gpu.indices.empty() || !gpu.primitive) return;
    const uint32_t mode = gpu.word(0x1E94) & 3;
    const bool fixed = mode == 0;
    if (!fixed && mode != 2) return;
    const auto [low, high] = std::minmax_element(gpu.indices.begin(), gpu.indices.end());
    if (*high - *low > 65535) return;
    const uint32_t first = *low, count = *high - first + 1;
    DrawCmd draw;
    draw.vertex_count = count;
    draw.scissor = {0, 0, gpu.width(), gpu.height()};
    std::array<std::vector<Vec4>, 16> attributes;
    const rt::Mem vertices = inlined ? rt::Mem{reinterpret_cast<uint8_t*>(gpu.inline_words.data()), gpu.inline_words.size() * 4} : mem;
    uint32_t inline_offset = 0;
    for (uint32_t attr = 0; attr < 16; ++attr) {
        const uint32_t format = gpu.word(kVertexFormat + attr * 4), size = vertex_bytes(format);
        if (!size) continue;
        const uint32_t stride = inlined ? inline_stride : (format >> 8) & 255;
        const uint32_t start = inlined ? inline_offset : gpu.word(kVertexOffset + attr * 4) & kGuestAddress;
        inline_offset += (size + 3u) & ~3u;
        if (!inlined && !start) continue;
        attributes[attr].resize(count);
        for (uint32_t index = 0; index < count; ++index)
            if (!read_vertex(vertices, uint64_t(start) + uint64_t(first + index) * stride, format, attributes[attr][index])) return;
        draw.inputs |= 1u << attr;
        draw.attributes[attr] = attributes[attr][0].data();
    }
    if (!(draw.inputs & 1)) return;
    Vec4 diffuse{1, 1, 1, 1};
    vsh::Program vertex_program;
    uint64_t vs_key = 0xE300000000000000ull | draw.inputs;
    if (fixed) {
        for (auto& position : attributes[0]) position = fixed_position(gpu, position);
        if (!(draw.inputs & 8)) {
            draw.inputs |= 8;
            draw.constant_inputs |= 8;
            draw.attributes[3] = diffuse.data();
        }
        if (gpu.word(0x0314) && (draw.inputs & 4) && gpu.word(0x0298) == 0) {
            attributes[3].resize(count);
            for (uint32_t index = 0; index < count; ++index)
                attributes[3][index] = directional_diffuse(gpu, attributes[2][index]);
            draw.constant_inputs &= ~8u;
            draw.attributes[3] = attributes[3][0].data();
        }
        vs_key |= uint64_t(draw.inputs);
        vertex_program = fixed_shader();
    } else {
        const uint32_t start = gpu.word(0x1EA0);
        if (start >= 136) return;
        for (uint32_t index = start; index < 136; ++index) {
            const uint32_t* words = gpu.program_words.data() + index * 4;
            vertex_program.code.push_back(vsh::decode_instruction(words));
            for (uint32_t part = 0; part < 4; ++part) vs_key = (vs_key ^ words[part]) * 1099511628211ull;
            if (vertex_program.code.back().final) break;
        }
        if (!vertex_program.code.back().final) return;
    }
    if (gpu.indexed && g_homer_loaded.load() && !gpu.captured_homer && std::getenv("QILIN_E3_DRAW_TRACE")) {
        Vec4 minimum{}, maximum{};
        minimum.fill(std::numeric_limits<float>::infinity());
        maximum.fill(-std::numeric_limits<float>::infinity());
        for (const auto& position : attributes[0]) {
            for (uint32_t axis = 0; axis < 4; ++axis) {
                minimum[axis] = std::min(minimum[axis], position[axis]);
                maximum[axis] = std::max(maximum[axis], position[axis]);
            }
        }
        qilin::log_error("alpha mesh %u: %u vertices, x %.1f..%.1f y %.1f..%.1f z %.4f..%.4f w %.1f..%.1f depth %x/%x\n",
                         gpu.frame + 1, count, minimum[0], maximum[0], minimum[1], maximum[1],
                         minimum[2] / 16777215.0, maximum[2] / 16777215.0, minimum[3], maximum[3],
                         gpu.word(0x030C), gpu.word(0x0354));
        static unsigned programs = 0;
        if (!fixed && programs++ < 2) {
            qilin::log_error("alpha mesh shader:\n%s\n", vsh::disassemble(vertex_program).c_str());
            for (uint32_t slot = 0; slot < 16; ++slot) {
                if (attributes[slot].empty()) continue;
                const auto& v = attributes[slot][0];
                qilin::log_error("alpha input %u %g %g %g %g\n", slot, v[0], v[1], v[2], v[3]);
            }
            for (uint32_t slot = 0; slot < kVsConstants; ++slot) {
                const float* v = gpu.vertex_uniforms.data() + slot * 4;
                if (v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 0) continue;
                qilin::log_error("alpha constant %d %g %g %g %g\n", int(slot) - 96, v[0], v[1], v[2], v[3]);
            }
        }
    }
    auto& vs = gpu.vertex_shaders[vs_key];
    if (vs.empty()) vs = gpu.renderer->vertex_shader(vertex_program, draw.inputs);

    CombinerSetup combiner{};
    std::array<float, kFsUniformVec4s * 4> fragment_uniforms{};
    const auto uniform = [&](uint32_t slot, uint32_t value) {
        const Vec4 color = argb(value);
        std::copy(color.begin(), color.end(), fragment_uniforms.begin() + 4 * slot);
    };
    for (uint32_t stage = 0; stage != 8; ++stage) {
        combiner.alpha_inputs[stage] = gpu.word(0x0260 + stage * 4);
        combiner.alpha_outputs[stage] = gpu.word(0x0AA0 + stage * 4);
        combiner.rgb_inputs[stage] = gpu.word(0x0AC0 + stage * 4);
        combiner.rgb_outputs[stage] = gpu.word(0x1E40 + stage * 4);
        uniform(kFsC0 + stage, gpu.word(0x0A60 + stage * 4));
        uniform(kFsC1 + stage, gpu.word(0x0A80 + stage * 4));
    }
    combiner.final_abcd = gpu.word(0x0288);
    combiner.final_efgh = gpu.word(0x028C);
    combiner.combiner_count = gpu.word(0x1E60);
    combiner.texture_modes = gpu.word(0x1E70);
    combiner.dot_mapping = gpu.word(0x1E74);
    combiner.input_texture = gpu.word(0x1E78);
    combiner.alpha_func = gpu.word(0x0300) ? gpu.word(0x033C) : 0;
    uniform(kFsFinalC0, gpu.word(0x1E20));
    uniform(kFsFinalC1, gpu.word(0x1E24));
    fragment_uniforms[kFsAlphaRef * 4] = float(gpu.word(0x0340) & 255) / 255;
    for (uint32_t stage = 0; stage != 4; ++stage) {
        const auto texture = texture_at(gpu, mem, stage);
        draw.textures[stage] = texture.id;
        combiner.texture_dims[stage] = texture.dims;
        if (!texture.id) combiner.texture_modes &= ~(31u << (5 * stage));
        fragment_uniforms[4 * (kFsTexScale + stage)] = texture.uscale;
        fragment_uniforms[4 * (kFsTexScale + stage) + 1] = texture.vscale;
        fragment_uniforms[4 * (kFsTexScale + stage) + 2] = 1.0f;
    }
    if (tracing) {
        qilin::log_error("alpha material: frame=%u batch=%u mode=%u vs=%llx vertices=%u inputs=%04x "
                         "color=%08x depth=%08x lighting=%x lights=%x depth_test=%x depth_write=%x "
                         "texture_modes=%08x effective_modes=%08x combiner=%08x final=%08x/%08x\n",
                         trace_frame, gpu.draws, mode, static_cast<unsigned long long>(vs_key), count,
                         draw.inputs, gpu.word(kSurfaceColor), gpu.word(0x0214), gpu.word(0x0314),
                         gpu.word(0x03BC), gpu.word(0x030C), gpu.word(0x035C), gpu.word(0x1E70),
                         combiner.texture_modes, combiner.combiner_count, combiner.final_abcd, combiner.final_efgh);
        qilin::log_error("  state color_material=%x ambient=%g,%g,%g emission=%g,%g,%g "
                         "cull=%x/%x/%x offset=%x/%g/%g texgen=%x/%x/%x/%x\n",
                         gpu.word(0x0298), gpu.scalar(0x0A10), gpu.scalar(0x0A14), gpu.scalar(0x0A18),
                         gpu.scalar(0x03A8), gpu.scalar(0x03AC), gpu.scalar(0x03B0),
                         gpu.word(0x0308), gpu.word(0x039C), gpu.word(0x03A0),
                         gpu.word(0x0338), gpu.scalar(0x0384), gpu.scalar(0x0388),
                         gpu.word(0x03C0), gpu.word(0x03D0), gpu.word(0x03E0), gpu.word(0x03F0));
        qilin::log_error("  output primitive=%u mask=%08x blend=%x/%x/%x/%x stencil=%x/%x ref=%x "
                         "masks=%x/%x ops=%x/%x/%x\n",
                         gpu.primitive, gpu.word(kColorMask), gpu.word(0x0304), gpu.word(0x0344), gpu.word(0x0348),
                         gpu.word(0x0350), gpu.word(0x032C), gpu.word(0x0364), gpu.word(0x0368),
                         gpu.word(0x036C), gpu.word(0x0360), gpu.word(0x0370), gpu.word(0x0374), gpu.word(0x0378));
        for (uint32_t attr = 0; attr < 16; ++attr) {
            if (attributes[attr].empty()) continue;
            const auto& v = attributes[attr].front();
            qilin::log_error("  attr %u format=%04x first=%g,%g,%g,%g\n",
                             attr, gpu.word(kVertexFormat + attr * 4), v[0], v[1], v[2], v[3]);
        }
        for (uint32_t stage = 0; stage < 8; ++stage) {
            if (stage < 4 && ((gpu.word(0x1E70) >> (5 * stage)) & 31u)) {
                const uint32_t base = 0x1B00 + stage * 0x40;
                qilin::log_error("  tex %u addr=%08x format=%08x control=%08x pitch=%08x rect=%08x host=%u\n",
                                 stage, gpu.word(base), gpu.word(base + 4), gpu.word(base + 12),
                                 gpu.word(base + 16), gpu.word(base + 28), draw.textures[stage]);
            }
            if (stage < (combiner.combiner_count & 15u))
                qilin::log_error("  stage %u rgb=%08x/%08x alpha=%08x/%08x\n", stage,
                                 combiner.rgb_inputs[stage], combiner.rgb_outputs[stage],
                                 combiner.alpha_inputs[stage], combiner.alpha_outputs[stage]);
        }
    }
    if (combiners_unsupported(combiner)) {
        if (tracing) qilin::log_error("  unsupported Alpha combiner\n");
        return;
    }
    const uint64_t fs_key = combiner.hash();
    auto& fs = gpu.fragment_shaders[fs_key];
    if (fs.empty()) fs = gpu.renderer->fragment_shader(combiner);

    std::vector<uint32_t> converted;
    const uint32_t* source = gpu.indices.data();
    const size_t length = gpu.indices.size();
    if (gpu.primitive == 7 || gpu.primitive == 8) {
        if (gpu.primitive == 7) {
            for (size_t k = 1; k + 1 < length; ++k)
                converted.insert(converted.end(), {source[0], source[k], source[k + 1]});
        } else {
            for (size_t k = 0; k + 3 < length; k += 4)
                converted.insert(converted.end(), {source[k], source[k + 1], source[k + 2], source[k], source[k + 2], source[k + 3]});
        }
        draw.primitive = Primitive::Triangles;
    } else {
        switch (gpu.primitive) {
            case 1: draw.primitive = Primitive::Points; break;
            case 2: draw.primitive = Primitive::Lines; break;
            case 4: draw.primitive = Primitive::LineStrip; break;
            case 5: draw.primitive = Primitive::Triangles; break;
            case 6: draw.primitive = Primitive::TriangleStrip; break;
            default:
                if (tracing) qilin::log_error("  unsupported Alpha primitive %u\n", gpu.primitive);
                return;
        }
        converted.assign(source, source + length);
    }
    if (converted.empty()) return;
    for (auto& index : converted) index -= first;
    draw.indices = converted.data();
    draw.index_count = static_cast<uint32_t>(converted.size());
    draw.vs_key = vs_key;
    draw.vs_code = &vs;
    draw.fs_key = fs_key;
    draw.fs_code = &fs;
    draw.vs_uniforms = gpu.vertex_uniforms.data();
    draw.fs_uniforms = fragment_uniforms.data();
    draw.depth_test = gpu.word(0x030C) != 0;
    // Kelvin gates depth writes on the depth test. The frontend leaves the
    // write mask enabled during its depth-disabled background passes.
    draw.depth_write = draw.depth_test && gpu.word(0x035C) != 0;
    const auto compare = gpu.word(0x0354);
    if (compare >= 0x200 && compare <= 0x207) draw.depth_compare = Compare(compare - 0x200);
    // Kelvin stores the channel enables in separate bytes of an ARGB word.
    const uint32_t color_mask = gpu.word(kColorMask);
    draw.write_mask = uint8_t(((color_mask >> 16) & 1) | ((color_mask >> 7) & 2) |
                              ((color_mask << 2) & 4) | ((color_mask >> 21) & 8));
    draw.stencil_test = gpu.word(0x032C) != 0;
    if (draw.stencil_test) {
        const uint32_t function = gpu.word(0x0364);
        if (function >= 0x200 && function <= 0x207) draw.stencil_compare = Compare(function - 0x200);
        draw.stencil_ref = uint8_t(gpu.word(0x0368));
        draw.stencil_read_mask = uint8_t(gpu.word(0x036C));
        draw.stencil_write_mask = uint8_t(gpu.word(0x0360));
        draw.stencil_fail = stencil_op(gpu.word(0x0370));
        draw.stencil_depth_fail = stencil_op(gpu.word(0x0374));
        draw.stencil_pass = stencil_op(gpu.word(0x0378));
    }
    draw.blend = gpu.word(0x0304) != 0;
    draw.src_color = draw.src_alpha = blend_factor(gpu.word(0x0344));
    draw.dst_color = draw.dst_alpha = blend_factor(gpu.word(0x0348));
    if (gpu.word(0x0308)) {
        const bool clockwise = gpu.word(0x03A0) == 0x900;
        const bool front = gpu.word(0x039C) == 0x404;
        draw.cull = clockwise == front ? Cull::Clockwise : Cull::CounterClockwise;
    }
    select_target(gpu);
    gpu.renderer->draw(draw);
    ++gpu.draws;
    if (gpu.indexed && (gpu.word(kSurfaceColor) & kGuestAddress) == gpu.back)
        ++gpu.indexed_draws;
}

void method(AlphaRenderer& gpu, const rt::Mem& mem, uint32_t id, uint32_t value) {
    gpu.registers[id / 4] = value;
    // These method writes also update the hardware constants that the
    // Alpha shaders read as c[-38] (scale) and c[-37] (offset).
    if (id >= kViewportScale && id < kViewportScale + 16)
        gpu.vertex_uniforms[kViewportScaleConstant * 4 + (id - kViewportScale) / 4] = std::bit_cast<float>(value);
    if (id >= kViewportOffset && id < kViewportOffset + 16)
        gpu.vertex_uniforms[kViewportOffsetConstant * 4 + (id - kViewportOffset) / 4] = std::bit_cast<float>(value);
    if (id >= 0x0B00 && id < 0x0B80) {
        if (gpu.program_write < gpu.program_words.size()) gpu.program_words[gpu.program_write++] = value;
    } else if (id >= 0x0B80 && id < 0x0C00) {
        if (gpu.constant_write < kVsConstants * 4) gpu.vertex_uniforms[gpu.constant_write++] = std::bit_cast<float>(value);
    } else if (id == 0x1E9C) gpu.program_write = value * 4;
    else if (id == 0x1EA4) gpu.constant_write = value * 4;
    else if (id == kBeginEnd) {
        if (value == 0) submit_draw(gpu, mem);
        gpu.primitive = value;
        gpu.indexed = false;
        gpu.indices.clear();
        gpu.inline_words.clear();
    } else if (id == kDrawArrays) {
        const uint32_t first = value & 0xFFFFFF, count = (value >> 24) + 1;
        for (uint32_t index = 0; index < count; ++index) gpu.indices.push_back(first + index);
    } else if (id == kIndex16 || id == kIndex32) {
        gpu.indices.push_back(id == kIndex16 ? value & 0xFFFF : value);
        if (id == kIndex16) gpu.indices.push_back(value >> 16);
        gpu.indexed = true;
    } else if (id == kInlineArray) gpu.inline_words.push_back(value);
    else if (id == 0x1D94) {
        const auto color = argb(gpu.word(0x1D90));
        const uint32_t depth = gpu.word(0x1D8C);
        const uint32_t flags = ((value & 0xF0) ? kClearColor : 0u) |
                               ((value & 1) ? kClearDepth : 0u) |
                               ((value & 2) ? kClearStencil : 0u);
        select_target(gpu);
        gpu.renderer->clear(nullptr, 0, flags, color.data(), float(depth >> 8) / 16777215.0f, depth & 255u);
    }
}

void process_ring(AlphaRenderer& gpu, const rt::Mem& mem, uint32_t begin, uint32_t end, uint32_t get, uint32_t put) {
    if (!get) get = begin;
    if (begin >= end || end > mem.size || get < begin || get >= end || put < begin || put >= end ||
        ((begin | end | get | put) & 3u)) return;
    uint32_t remaining = (put >= get ? put - get : end - get + put - begin) / 4;
    auto next = [&] {
        const uint32_t word = rt::ld32(mem, get, 0);
        get += 4;
        if (get == end) get = begin;
        --remaining;
        return word;
    };
    while (remaining) {
        const uint32_t packet = next();
        if (!packet) continue;
        if ((packet & 3u) == 1 || (packet & 0xE0000000u) == 0x20000000u) {
            const uint32_t target = packet & 0x0FFFFFFCu;
            if (target < begin || target >= end) return;
            const uint32_t skipped = (target >= get ? target - get : end - get + target - begin) / 4;
            if (skipped > remaining) return;
            remaining -= skipped;
            get = target;
            continue;
        }
        const uint32_t count = (packet >> 18) & 0x7FF;
        if (packet & 0xA0030003u || count > remaining) return;
        uint32_t id = packet & 0x1FFC;
        const uint32_t step = packet & 0x40000000u ? 0 : 4;
        for (uint32_t word = 0; word < count; ++word, id += step) {
            const uint32_t value = next();
            if (id < 0x2000 && (packet & 0xE000u) == 0) method(gpu, mem, id, value);
        }
    }
}

}  // namespace

void roadrage_e3_cheat_before(rt::Context& c, uint32_t fn) {
    const rt::Mem mem{c.mem, c.mem_size};
    switch (fn) {
        case roadrage_e3::kRaceTimerTick:
            if (c.ecx != kRaceTimer || !race_timer_active(mem)) break;
            if (g_cheats.extend.exchange(false)) {
                const auto remaining = rt::ld32(mem, kRaceTimer + 8, 0);
                constexpr uint32_t max_time = 999000;
                const uint32_t extended = remaining < max_time
                    ? std::min(remaining + kExtraTimeMs, max_time) : remaining;
                rt::st32(mem, kRaceTimer + 8, extended, 0);
                qilin::log_out("qilin_run: Alpha cheat race timer %u -> %u ms\n", remaining, extended);
            }
            // Zero the elapsed milliseconds before the guest counts down.
            if (g_cheats.freeze) rt::st32(mem, c.esp + 12, 0, 0);
            break;
        case roadrage_e3::kLocationEnter: {
            // Apply the toggle every time the cached screen opens, before it
            // refreshes the availability colours for its six list entries.
            const uint32_t list = rt::ld32(mem, c.ecx + 0x48, 0);
            if (!list || rt::ld32(mem, list + 0x20, 0) < kMapCount) break;
            const uint32_t enabled = rt::ld32(mem, list + 0x1C, 0);
            if (!enabled || uint64_t(enabled) + kMapCount > mem.size) break;
            for (uint32_t map = kDefaultMapCount; map < kMapCount; ++map)
                rt::st8(mem, enabled + map, g_cheats.maps ? 1 : 0, 0);
            break;
        }
        case roadrage_e3::kLocationMessage: {
            if (!g_cheats.maps || arg(c, 0) != 10 || rt::ld32(mem, c.ecx + 8, 0) != 2) break;
            const uint32_t list = rt::ld32(mem, c.ecx + 0x48, 0);
            if (!list) break;
            const uint32_t map = rt::ld32(mem, list + 0x28, 0);
            if (map < kDefaultMapCount || map >= kMapCount) break;
            g_location_list = list;
            g_selected_location = map;
            // Use the original confirm/transition path, then replace the
            // selected location before its next update advances the screen.
            rt::st32(mem, list + 0x28, 0, 0);
            break;
        }
        case roadrage_e3::kResolveContact: {
            if (!g_cheats.noclip) break;
            const uint32_t contact = rt::ld32(mem, c.ecx + 0x10, 0);
            if (!contact || uint64_t(contact) + 0x24 > mem.size) break;
            const uint8_t enabled = rt::ld8(mem, contact + 0x1A, 0);
            if (!enabled || (!player_contact_side(mem, contact, 0) && !player_contact_side(mem, contact, 1))) break;
            g_suppressed_contact = contact;
            g_contact_enabled = enabled;
            rt::st8(mem, contact + 0x1A, 0, 0);
            if (!g_cheats.reported_contact.exchange(true))
                qilin::log_out("qilin_run: Alpha cheat no clip suppressed a player contact\n");
            break;
        }
    }
}

void roadrage_e3_cheat_after(rt::Context& c, uint32_t fn) {
    const rt::Mem mem{c.mem, c.mem_size};
    switch (fn) {
        case roadrage_e3::kCharacterLocked:
            if (g_cheats.characters) c.eax &= ~0xFFu;
            break;
        case roadrage_e3::kPlayerVehicleMeshName: {
            constexpr char missing_mesh[] = "familysedan", supplied_mesh[] = "fsedan";
            if (!g_cheats.characters || !c.eax || uint64_t(c.eax) + sizeof missing_mesh > mem.size ||
                std::memcmp(mem.base + c.eax, missing_mesh, sizeof missing_mesh) != 0) break;
            // Both the loader and the vehicle constructor use this name.
            // The getter returns the current player's writable mesh-name
            // field. Replace the missing placeholder in that runtime copy.
            std::memcpy(mem.base + c.eax, supplied_mesh, sizeof supplied_mesh);
            break;
        }
        case roadrage_e3::kLocationMessage:
            if (g_location_list) {
                rt::st32(mem, std::exchange(g_location_list, 0u) + 0x28, g_selected_location, 0);
                rt::st32(mem, kLocationSetting, g_selected_location, 0);
                qilin::log_out("qilin_run: Alpha cheat selected map slot %u\n", g_selected_location);
            }
            break;
        case roadrage_e3::kResolveContact:
            if (g_suppressed_contact)
                rt::st8(mem, std::exchange(g_suppressed_contact, 0u) + 0x1A, g_contact_enabled, 0);
            break;
    }
}

void configure_roadrage_e3_renderer(const D3dConfig& config) {
    g_config = config;
    if (config.window) add_idle_hook([](rt::Context& c) {
        if (!sched::on_main_thread()) return;
        bool show_cheats = false;
        if (!g_frame_limit_reached.load()) g_config.window->pump(g_config.input, [&](const SDL_Event& event) {
            if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat || event.key.scancode != SDL_SCANCODE_F10)
                return false;
            show_cheats = true;
            return true;
        });
        if (show_cheats) show_cheat_menu(c);
        if (g_frame_limit_reached.load() || g_config.window->quit_requested() || quit_asked()) {
            shutdown_player();
            std::exit(0);
        }
    });
}

void initialize_roadrage_e3_renderer(const rt::Context& c, uint32_t device, uint32_t presentation) {
    const rt::Mem mem{c.mem, c.mem_size};
    Config config;
    config.width = rt::ld32(mem, presentation, 0);
    config.height = rt::ld32(mem, presentation + 4, 0);
    config.depth_stencil = true;
    config.gpu = g_config.gpu;
    config.pipeline_cache = g_config.pipeline_cache;
    if (platform::Window* window = g_config.window) {
        config.surface.instance_extensions = window->vulkan_instance_extensions();
        config.surface.loader = window->vulkan_loader();
        config.surface.create = [window](void* instance, std::string* error) { return window->create_surface(instance, error); };
        config.surface.size = [window](uint32_t* width, uint32_t* height) { window->pixel_size(width, height); };
    }
    std::string error;
    auto renderer = Renderer::create(config, &error);
    if (!renderer) {
        qilin::log_error("qilin: Alpha Vulkan initialization failed: %s\n", error.c_str());
        rt::trap(0x0051D380, "Alpha graphics renderer initialization failed");
    }
    auto gpu = std::make_unique<AlphaRenderer>();
    gpu->renderer = std::move(renderer);
    gpu->registers[kColorMask / 4] = kAllColorChannels;
    gpu->back = rt::ld32(mem, device + 0x1D64, 0) & kGuestAddress;
    gpu->vertex_uniforms[kVsScreen * 4] = 2.0f / float(config.width);
    gpu->vertex_uniforms[kVsScreen * 4 + 1] = 2.0f / float(config.height);
    gpu->vertex_uniforms[kVsScreen * 4 + 2] = 1.0f / 16777215.0f;
    gpu->vertex_uniforms[kVsPixels * 4] = gpu->vertex_uniforms[kVsPixels * 4 + 1] = 1.0f;
    g_alpha = std::move(gpu);
    qilin::log_out("qilin_run: Alpha Vulkan renderer at %ux%u\n", config.width, config.height);
}

void submit_roadrage_e3_commands(const rt::Context& c, uint32_t device, uint32_t put, bool submit) {
    if (!g_alpha || g_frame_limit_reached.load()) return;
    auto& gpu = *g_alpha;
    const rt::Mem mem{c.mem, c.mem_size};
    process_ring(gpu, mem, rt::ld32(mem, device + 0x10, 0), rt::ld32(mem, device + 0x14, 0),
                 rt::ld32(mem, device + 0x18, 0), put);
    const uint32_t swap = rt::ld32(mem, device + 0x26F0, 0);
    // Split submissions can happen while Present is still building its
    // commands. This return address is after the SDK's final Present submit.
    if (!submit || rt::ld32(mem, c.esp, 0) != 0x00517C67 || swap == gpu.swap) return;
    gpu.swap = swap;
    ++gpu.frame;
    if (gpu.frame % 120 == 0) {
        for (auto item = gpu.textures.begin(); item != gpu.textures.end();) {
            if (gpu.frame - item->second.last_frame > 600) {
                if (item->second.id) gpu.renderer->destroy_texture(item->second.id);
                item = gpu.textures.erase(item);
            } else ++item;
        }
    }
    gpu.renderer->copy_back_to_front();
    gpu.renderer->present(false);
    frame_shown();
    const bool homer = !gpu.captured_homer && g_homer_loaded.load() && gpu.indexed_draws && gpu.draws;
    if (homer || (!g_config.dump_dir.empty() && gpu.frame % g_config.dump_every == 0)) {
        if (!g_config.dump_dir.empty()) {
            const std::string name = homer ? "homer-intro-first.png" : strf("frame_%05u.png", gpu.frame);
            const auto path = g_config.dump_dir + "/" + name;
            if (write_png(path, gpu.renderer->read_front_buffer()))
                qilin::log_out("qilin_run: captured Alpha frame %u (%u draw batches) in %s\n", gpu.frame, gpu.draws, path.c_str());
        }
        gpu.captured_homer |= homer;
    }
    gpu.draws = gpu.indexed_draws = 0;
    if (g_config.max_frames && gpu.frame >= g_config.max_frames) {
        // The title's render thread can reach the limit, but SDL playback and
        // the window have to be destroyed by the main host thread.
        if (g_config.window) {
            g_frame_limit_reached.store(true);
            return;
        }
        shutdown_player();
        std::exit(0);
    }
}

void note_roadrage_e3_homer_loaded() { g_homer_loaded.store(true); }

void shutdown_roadrage_e3_renderer() {
    if (!g_alpha) return;
    g_alpha.reset();
    gfx::finish_png_writes();
}
}
