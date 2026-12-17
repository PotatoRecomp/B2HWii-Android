#pragma once

#include "gpu.hpp"

namespace aurora::webgpu::fsr {
// AMD FidelityFX Super Resolution 1 (EASU edge-adaptive upscale + RCAS sharpen), for presenting a
// game image rendered below the screen's resolution.
// ModeLite: RCAS over a bilinear upscale in the final pass (cheap enough for small phone GPUs).
// ModeFull: EASU into a texture the size of the viewport, then RCAS.
enum Mode : int { ModeOff = 0, ModeLite = 1, ModeFull = 2 };
void set_mode(int mode) noexcept;
int mode() noexcept;
// Full mode upscales `source` (bound with the copy bind group layout) into an internal texture the
// size of `viewport`; light mode only latches `source`. Returns false when FSR is off or the image
// is not being enlarged; then the caller draws with the plain copy pipeline as before.
bool encode_upscale(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& source,
                    const wgpu::Extent3D& sourceSize, const Viewport& viewport);
// Draws the (upscaled and) sharpened result of the last encode_upscale into `pass`, whose viewport
// must be the same `viewport` and whose target has the surface format.
void draw_sharpened(const wgpu::RenderPassEncoder& pass);
// AURORA_FSR_IN_PRESENT (default on; =0 keeps the display-size output pass): FSR's sharpening drawn by
// the presentation pass itself, pre-rotated, instead of into a display-size image the presenter then
// copies (aurora.cpp encode_presentation_lite). Lite samples a source-size copy of the game image;
// Full keeps EASU's display-size output and only RCAS moves into the presentation pass.
bool in_present_enabled() noexcept;
// Whether FSR draws `sourceSize` into `viewport` (as encode_upscale decides) and, if so, whether lite
// (RCAS over bilinear) or Full (EASU, then RCAS). Builds the presentation pipelines on first use.
bool plan_present(const wgpu::Extent3D& sourceSize, const Viewport& viewport, bool& lite);
// A viewport-size texture for encode_easu, sampled by the presentation pass.
TextureWithSampler create_present_target(uint32_t width, uint32_t height);
// The output-size parameters of a presentation job, fixed once made (cached per size).
wgpu::BindGroup present_params(uint32_t width, uint32_t height);
// EASU from `source` (copy bind group layout) into `target`, the size `params` was made for.
void encode_easu(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& source, const wgpu::TextureView& target,
                 const wgpu::BindGroup& params);
// The presentation-pass pipeline for a swapchain rotation (0/90/180/270): `sampled` RCAS over bilinear
// taps (lite, or a swapchain image not the surface's size), else RCAS over texel loads (Full, one
// swapchain pixel per output pixel). Bind group 0 the image, 1 present_params. Null if not built.
wgpu::RenderPipeline present_pipeline(int rotation, bool sampled);
void shutdown() noexcept;
} // namespace aurora::webgpu::fsr
