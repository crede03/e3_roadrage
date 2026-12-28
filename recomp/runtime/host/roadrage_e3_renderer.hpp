#pragma once

#include <cstdint>

namespace qilin::rt { struct Context; }

namespace qilin::host {
struct D3dConfig;
void configure_roadrage_e3_renderer(const D3dConfig& config);
void initialize_roadrage_e3_renderer(const rt::Context& c, uint32_t device, uint32_t presentation);
void submit_roadrage_e3_commands(const rt::Context& c, uint32_t device, uint32_t put, bool submit);
void note_roadrage_e3_homer_loaded();
void shutdown_roadrage_e3_renderer();
void roadrage_e3_cheat_before(rt::Context& c, uint32_t fn);
void roadrage_e3_cheat_after(rt::Context& c, uint32_t fn);
}
