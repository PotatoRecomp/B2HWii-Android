#include "gx/gx_thread.hpp"
#include "imgui.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include <webgpu/webgpu_cpp.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_render.h>

#include "fs_helper.hpp"
#include "internal.hpp"
#include "webgpu/gpu.hpp"
#include "window.hpp"

#define IMGUI_IMPL_WEBGPU_BACKEND_DAWN
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_sdlrenderer3.h"
#include "backends/imgui_impl_wgpu.h"
#include "tracy/Tracy.hpp"

namespace aurora::imgui {
static float g_scale;
static std::string g_imguiLog{};
static bool g_useSdlRenderer = false;
// Set once ImGui::Render() has produced this frame's draw data. Interpolation encodes up to four
// ImGui passes per frame, and every one of them used to rebuild the draw lists from scratch.
static bool g_frameDataBuilt = false;

static std::vector<SDL_Texture*> g_sdlTextures;
static std::vector<wgpu::Texture> g_wgpuTextures;

void remove_legacy_ini_file(const char* basePath) noexcept {
  if (basePath == nullptr || *basePath == '\0') {
    return;
  }

  std::error_code ec;
  std::filesystem::remove(fs_path_from_string(basePath) / "imgui.ini", ec);
}

// The runtime's performance overlay fonts (settings_overlay.cpp finds them by name): Roboto Medium from
// the app's assets (SDL reads the APK there), baked large so the overlay draws it scaled down and sharp.
// The default font stays first, so every other window is unchanged. Without the file nothing is added.
static void add_overlay_fonts(ImGuiIO& io) noexcept {
  io.Fonts->AddFontDefault();
  static const ImWchar kDigits[] = {0x0020, 0x0020, 0x002D, 0x002D, 0x0030, 0x0039, 0x0046, 0x0046,
                                    0x0050, 0x0050, 0x0053, 0x0053, 0};
  const auto add = [&io](const char* name, float pixels, const ImWchar* ranges) {
    size_t size = 0;
    void* data = ImFileLoadToMemory("fonts/Roboto-Medium.ttf", "rb", &size);
    if (data == nullptr || size == 0) {
      if (data != nullptr) IM_FREE(data);
      return false;
    }
    ImFontConfig config;
    config.FontDataOwnedByAtlas = true;
    config.OversampleH = 2;
    config.OversampleV = 1;
    ImFormatString(config.Name, IM_ARRAYSIZE(config.Name), "%s", name);
    return io.Fonts->AddFontFromMemoryTTF(data, static_cast<int>(size), pixels, &config, ranges) != nullptr;
  };
  if (add("BasaraOverlay", 40.0f, io.Fonts->GetGlyphRangesDefault())) {
    add("BasaraOverlayDigits", 96.0f, kDigits);
  }
}

void create_context() noexcept {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
  remove_legacy_ini_file(g_config.userPath);
  remove_legacy_ini_file(g_config.cachePath);
  g_imguiLog = std::string{g_config.cachePath} + "/imgui.log";
  io.IniFilename = nullptr;
  io.LogFilename = g_imguiLog.c_str();
  ImGui::LoadIniSettingsFromMemory("", 0);
  io.WantSaveIniSettings = false;
  add_overlay_fonts(io);
}

void initialize() noexcept {
  ZoneScoped;
  SDL_Renderer* renderer = window::get_sdl_renderer();
  ImGui_ImplSDL3_InitForSDLRenderer(window::get_sdl_window(), renderer);
  g_useSdlRenderer = renderer != nullptr;
  if (g_useSdlRenderer) {
    ImGui_ImplSDLRenderer3_Init(renderer);
  } else {
    ImGui_ImplWGPU_InitInfo info;
    info.Device = webgpu::g_device.Get();
    info.RenderTargetFormat = static_cast<WGPUTextureFormat>(webgpu::g_graphicsConfig.surfaceConfiguration.format);
    // Interpolation records up to four ImGui passes in one command buffer, so keep three logical
    // frames of renderer resources to stop them overwriting each other's vertex/index buffers.
    info.NumFramesInFlight = 12;
    ImGui_ImplWGPU_Init(&info);
  }
}

void shutdown() noexcept {
  ZoneScoped;
  // Startup can fail before either backend initializes. A context alone does
  // not mean its renderer/platform backend owns resources to release.
  if (ImGui::GetCurrentContext() != nullptr) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.BackendRendererUserData != nullptr) {
      if (g_useSdlRenderer) {
        ImGui_ImplSDLRenderer3_Shutdown();
      } else {
        ImGui_ImplWGPU_Shutdown();
      }
    }
    if (io.BackendPlatformUserData != nullptr) {
      ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext();
  }
  for (const auto& texture : g_sdlTextures) {
    SDL_DestroyTexture(texture);
  }
  g_sdlTextures.clear();
  g_wgpuTextures.clear();
  g_useSdlRenderer = false;
  g_scale = 0.f;
  g_frameDataBuilt = false;
}

void process_event(const SDL_Event& event) noexcept {
  auto renderEvent = event;
  if (g_useSdlRenderer) {
    if (SDL_Renderer* renderer = window::get_sdl_renderer()) {
      SDL_ConvertEventToRenderCoordinates(renderer, &renderEvent);
    }
  }
  ImGui_ImplSDL3_ProcessEvent(&renderEvent);
}

bool wants_capture_event(const SDL_Event& event) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return false;
  }

  const ImGuiIO& io = ImGui::GetIO();
  switch (event.type) {
  case SDL_EVENT_MOUSE_MOTION:
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
  case SDL_EVENT_MOUSE_WHEEL:
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_FINGER_MOTION:
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
    return io.WantCaptureMouse;
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
  case SDL_EVENT_TEXT_INPUT:
    return io.WantCaptureKeyboard || io.WantTextInput;
  default:
    return false;
  }
}

void new_frame(const AuroraWindowSize& size) noexcept {
  ZoneScoped;
  ImVec2 framebufferScale{
      size.width > 0 ? static_cast<float>(size.native_fb_width) / static_cast<float>(size.width) : 1.0f,
      size.height > 0 ? static_cast<float>(size.native_fb_height) / static_cast<float>(size.height) : 1.0f,
  };
  ImVec2 displaySize{static_cast<float>(size.width), static_cast<float>(size.height)};

  if (g_useSdlRenderer) {
    if (SDL_Renderer* renderer = window::get_sdl_renderer()) {
      float renderScaleX = 1.0f;
      float renderScaleY = 1.0f;
      SDL_GetRenderScale(renderer, &renderScaleX, &renderScaleY);
      if (renderScaleX > 0.0f && renderScaleY > 0.0f &&
          (std::fabs(renderScaleX - 1.0f) > 0.0001f || std::fabs(renderScaleY - 1.0f) > 0.0001f)) {
        int outputWidth = static_cast<int>(size.native_fb_width);
        int outputHeight = static_cast<int>(size.native_fb_height);
        SDL_GetRenderOutputSize(renderer, &outputWidth, &outputHeight);
        displaySize = {
            static_cast<float>(outputWidth) / renderScaleX,
            static_cast<float>(outputHeight) / renderScaleY,
        };
        framebufferScale = {renderScaleX, renderScaleY};
      }
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    g_scale = size.scale;
  } else {
    if (g_scale != size.scale || !ImGui::GetIO().Fonts->IsBuilt()) {
      std::lock_guard gpuLock(aurora::renderer_gpu_mutex());
      if (g_scale != size.scale) {
        if (g_scale > 0.f) {
          ImGui_ImplWGPU_CreateDeviceObjects();
        }
        g_scale = size.scale;
      }
      if (!ImGui::GetIO().Fonts->IsBuilt()) {
        ImGui_ImplWGPU_CreateDeviceObjects();
      }
    }
    ImGui_ImplWGPU_NewFrame();
  }
  ImGui_ImplSDL3_NewFrame();

  ImGuiIO& io = ImGui::GetIO();
  io.DisplayFramebufferScale = framebufferScale;
  ImGui::GetIO().DisplaySize = displaySize;
  ImGui::NewFrame();
  g_frameDataBuilt = false;
}

void render_frame_data() noexcept {
  ZoneScoped;
  if (g_frameDataBuilt) {
    return;
  }
  ImGui::Render();
  auto* data = ImGui::GetDrawData();
  data->FramebufferScale = ImGui::GetIO().DisplayFramebufferScale;
  g_frameDataBuilt = true;
}

void render(const wgpu::RenderPassEncoder& pass) noexcept {
  ZoneScoped;
  render_frame_data();

  auto* data = ImGui::GetDrawData();
  if (g_useSdlRenderer) {
    SDL_Renderer* renderer = window::get_sdl_renderer();
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(data, renderer);
    SDL_RenderPresent(renderer);
  } else {
    pass.PushDebugGroup("Aurora: Dear Imgui");
    ImGui_ImplWGPU_RenderDrawData(data, pass.Get());
    pass.PopDebugGroup();
  }
}

bool frame_draw_bounds(uint32_t width, uint32_t height, PixelRect& out) noexcept {
  out = {};
  if (g_useSdlRenderer) {
    return false;
  }
  render_frame_data();
  const ImDrawData* data = ImGui::GetDrawData();
  if (data == nullptr || data->CmdListsCount == 0) {
    return true;
  }
  const ImVec2 scale = data->FramebufferScale;
  if (!(scale.x > 0.f) || !(scale.y > 0.f)) {
    return false;
  }
  // ImGui_ImplWGPU_RenderDrawData clips to its own framebuffer (display size times scale) too.
  const double fbWidth = std::min<double>(width, std::floor(static_cast<double>(data->DisplaySize.x) * scale.x));
  const double fbHeight = std::min<double>(height, std::floor(static_cast<double>(data->DisplaySize.y) * scale.y));
  if (!(fbWidth > 0.0) || !(fbHeight > 0.0)) {
    return true;
  }
  double x0 = fbWidth;
  double y0 = fbHeight;
  double x1 = 0.0;
  double y1 = 0.0;
  for (int n = 0; n < data->CmdListsCount; ++n) {
    const ImDrawList* list = data->CmdLists[n];
    if (list == nullptr || list->VtxBuffer.Size == 0) {
      continue;
    }
    ImVec4 clip{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
    bool drawn = false;
    for (const ImDrawCmd& cmd : list->CmdBuffer) {
      if (cmd.UserCallback != nullptr) {
        if (cmd.UserCallback == ImDrawCallback_ResetRenderState) {
          continue;
        }
        return false;  // a callback may draw anything
      }
      if (cmd.ElemCount == 0) {
        continue;
      }
      clip.x = std::min(clip.x, cmd.ClipRect.x);
      clip.y = std::min(clip.y, cmd.ClipRect.y);
      clip.z = std::max(clip.z, cmd.ClipRect.z);
      clip.w = std::max(clip.w, cmd.ClipRect.w);
      drawn = true;
    }
    if (!drawn) {
      continue;
    }
    ImVec2 vmin{FLT_MAX, FLT_MAX};
    ImVec2 vmax{-FLT_MAX, -FLT_MAX};
    for (const ImDrawVert& v : list->VtxBuffer) {
      vmin.x = std::min(vmin.x, v.pos.x);
      vmin.y = std::min(vmin.y, v.pos.y);
      vmax.x = std::max(vmax.x, v.pos.x);
      vmax.y = std::max(vmax.y, v.pos.y);
    }
    const double left = (static_cast<double>(std::max(vmin.x, clip.x)) - data->DisplayPos.x) * scale.x;
    const double top = (static_cast<double>(std::max(vmin.y, clip.y)) - data->DisplayPos.y) * scale.y;
    const double right = (static_cast<double>(std::min(vmax.x, clip.z)) - data->DisplayPos.x) * scale.x;
    const double bottom = (static_cast<double>(std::min(vmax.y, clip.w)) - data->DisplayPos.y) * scale.y;
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom)) {
      return false;
    }
    if (!(right > left) || !(bottom > top)) {
      continue;
    }
    x0 = std::min(x0, std::floor(left) - 1.0);
    y0 = std::min(y0, std::floor(top) - 1.0);
    x1 = std::max(x1, std::ceil(right) + 1.0);
    y1 = std::max(y1, std::ceil(bottom) + 1.0);
  }
  x0 = std::clamp(x0, 0.0, fbWidth);
  y0 = std::clamp(y0, 0.0, fbHeight);
  x1 = std::clamp(x1, x0, fbWidth);
  y1 = std::clamp(y1, y0, fbHeight);
  if (!(x1 > x0) || !(y1 > y0)) {
    return true;
  }
  out = PixelRect{
      .x = static_cast<uint32_t>(x0),
      .y = static_cast<uint32_t>(y0),
      .width = static_cast<uint32_t>(x1 - x0),
      .height = static_cast<uint32_t>(y1 - y0),
  };
  return true;
}

void render_region(const wgpu::RenderPassEncoder& pass, const PixelRect& rect) noexcept {
  ZoneScoped;
  if (g_useSdlRenderer || rect.width == 0 || rect.height == 0) {
    return;
  }
  render_frame_data();
  ImDrawData* data = ImGui::GetDrawData();
  if (data == nullptr) {
    return;
  }
  const ImVec2 scale = data->FramebufferScale;
  if (!(scale.x > 0.f) || !(scale.y > 0.f)) {
    return;
  }
  // The backend maps DisplayPos to the target's corner and sets a viewport of DisplaySize times the
  // scale: with DisplayPos moved by the rectangle's origin, every vertex and clip rectangle lands on
  // the pixel it has in the whole framebuffer, less that origin. The viewport stays inside the target
  // (WebGPU), so the size is rounded down where the division rounded it up.
  const ImVec2 savedPos = data->DisplayPos;
  const ImVec2 savedSize = data->DisplaySize;
  float displayWidth = static_cast<float>(rect.width) / scale.x;
  while (displayWidth > 0.f && displayWidth * scale.x > static_cast<float>(rect.width)) {
    displayWidth = std::nextafter(displayWidth, 0.f);
  }
  float displayHeight = static_cast<float>(rect.height) / scale.y;
  while (displayHeight > 0.f && displayHeight * scale.y > static_cast<float>(rect.height)) {
    displayHeight = std::nextafter(displayHeight, 0.f);
  }
  data->DisplayPos = ImVec2(savedPos.x + static_cast<float>(rect.x) / scale.x,
                            savedPos.y + static_cast<float>(rect.y) / scale.y);
  data->DisplaySize = ImVec2(displayWidth, displayHeight);
  pass.PushDebugGroup("Aurora: Dear Imgui overlay");
  ImGui_ImplWGPU_RenderDrawData(data, pass.Get());
  pass.PopDebugGroup();
  data->DisplayPos = savedPos;
  data->DisplaySize = savedSize;
}

ImTextureID add_texture(uint32_t width, uint32_t height, const uint8_t* data) noexcept {
  if (SDL_Renderer* renderer = window::get_sdl_renderer()) {
    SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, width, height);
    SDL_UpdateTexture(texture, nullptr, data, width * 4);
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    g_sdlTextures.push_back(texture);
    return reinterpret_cast<ImTextureID>(texture);
  }
  const wgpu::Extent3D size{
      .width = width,
      .height = height,
      .depthOrArrayLayers = 1,
  };
  const wgpu::TextureDescriptor textureDescriptor{
      .label = "imgui texture",
      .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
      .dimension = wgpu::TextureDimension::e2D,
      .size = size,
      .format = wgpu::TextureFormat::RGBA8Unorm,
      .mipLevelCount = 1,
      .sampleCount = 1,
  };
  const wgpu::TextureViewDescriptor textureViewDescriptor{
      .label = "imgui texture view",
      .format = wgpu::TextureFormat::RGBA8Unorm,
      .dimension = wgpu::TextureViewDimension::e2D,
      .mipLevelCount = WGPU_MIP_LEVEL_COUNT_UNDEFINED,
      .arrayLayerCount = WGPU_ARRAY_LAYER_COUNT_UNDEFINED,
  };
  auto texture = webgpu::g_device.CreateTexture(&textureDescriptor);
  auto textureView = texture.CreateView(&textureViewDescriptor);
  {
    const wgpu::TexelCopyTextureInfo dstView{
        .texture = texture,
    };
    const wgpu::TexelCopyBufferLayout dataLayout{
        .bytesPerRow = 4 * width,
        .rowsPerImage = height,
    };
    webgpu::g_queue.WriteTexture(&dstView, data, width * height * 4, &dataLayout, &size);
  }
  g_wgpuTextures.push_back(texture);
  return reinterpret_cast<ImTextureID>(textureView.MoveToCHandle());
}
} // namespace aurora::imgui

// C bindings
extern "C" {
ImTextureID aurora_imgui_add_texture(uint32_t width, uint32_t height, const void* rgba8) {
  AURORA_GX_SYNC(Other);
  return aurora::imgui::add_texture(width, height, static_cast<const uint8_t*>(rgba8));
}
}
