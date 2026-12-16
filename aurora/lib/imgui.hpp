#pragma once

#include <aurora/event.h>

#include <cstdint>

union SDL_Event;

namespace wgpu {
class RenderPassEncoder;
} // namespace wgpu

namespace aurora::imgui {
void create_context() noexcept;
void initialize() noexcept;
void shutdown() noexcept;

void process_event(const SDL_Event& event) noexcept;
bool wants_capture_event(const SDL_Event& event) noexcept;
void new_frame(const AuroraWindowSize& size) noexcept;
// Build this frame's ImGui draw data. Idempotent for the rest of the frame: the lists are built
// once and every presentation slot replays them. Reset by new_frame.
void render_frame_data() noexcept;
void render(const wgpu::RenderPassEncoder& pass) noexcept;

// A rectangle of the framebuffer, in pixels.
struct PixelRect {
  uint32_t x = 0;
  uint32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;
};
// The pixels of a width x height framebuffer that this frame's draw data can touch: each draw
// list's vertices cut by its clip rectangles, a pixel wider on each side. Width 0 when it draws
// nothing. False when that cannot be known (the SDL renderer, draw callbacks).
bool frame_draw_bounds(uint32_t width, uint32_t height, PixelRect& out) noexcept;
// render() into a pass whose target is `rect` of the framebuffer: the same pixels, moved by the
// rectangle's origin (AURORA_PRESENT_LITE's overlay).
void render_region(const wgpu::RenderPassEncoder& pass, const PixelRect& rect) noexcept;
} // namespace aurora::imgui
