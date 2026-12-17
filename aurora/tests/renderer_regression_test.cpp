#include "gx_test_common.hpp"
#include "gfx/staging_map.hpp"
#include "gx/pipeline.hpp"
#include "dolphin/gx/GXAurora.h"

#include <bit>
#include <cstdlib>
#include <cmath>
#include <thread>

extern "C" void AuroraSetGxStatTiming(bool enabled);
extern "C" void AuroraTakeGxStats(uint64_t* processNanos, uint64_t* lockNanos, uint64_t* draws);
extern "C" uint64_t AuroraGxDrawsTotal();

using aurora::gx::g_gxState;

namespace {
std::vector<u8> draw(GXPrimitive primitive, u16 count, GXVtxFmt format = GX_VTXFMT0) {
  std::vector<u8> bytes{static_cast<u8>(primitive | format), static_cast<u8>(count >> 8),
                        static_cast<u8>(count)};
  bytes.resize(3 + count);
  return bytes;
}

std::vector<u8> draw_sized(GXPrimitive primitive, u16 count, u32 vtxSize) {
  std::vector<u8> bytes{static_cast<u8>(primitive | GX_VTXFMT0), static_cast<u8>(count >> 8), static_cast<u8>(count)};
  bytes.resize(3 + count * vtxSize);
  return bytes;
}

void put_be(std::vector<u8>& out, u64 value, int bytes) {
  for (int i = bytes - 1; i >= 0; --i) out.push_back(static_cast<u8>(value >> (i * 8)));
}

// XF memory write of `words` at `addr` (GX_LOAD_XF_REG), as GXLoadPosMtxImm and the light loads send it.
std::vector<u8> xf_load(u16 addr, const std::vector<f32>& words) {
  std::vector<u8> bytes{GX_LOAD_XF_REG};
  put_be(bytes, (static_cast<u32>(words.size() - 1) << 16) | addr, 4);
  for (const f32 word : words) put_be(bytes, std::bit_cast<u32>(word), 4);
  return bytes;
}

std::vector<u8> tlut_load(u8 idx, const void* data, u32 format, u16 entries, u32 objId, u32 version) {
  std::vector<u8> bytes{GX_LOAD_AURORA};
  put_be(bytes, GX_LOAD_AURORA_TLUT, 2);
  bytes.push_back(idx);
  put_be(bytes, reinterpret_cast<uintptr_t>(data), 8);
  put_be(bytes, format, 4);
  put_be(bytes, entries, 2);
  put_be(bytes, objId, 4);
  put_be(bytes, version, 4);
  return bytes;
}

std::vector<u8> array_base(GXAttr attr, const void* data, u32 size, bool le = false) {
  std::vector<u8> bytes{GX_LOAD_AURORA};
  put_be(bytes, GX_LOAD_AURORA_ARRAYBASE + (attr - GX_VA_POS), 2);
  put_be(bytes, reinterpret_cast<uintptr_t>(data), 8);
  put_be(bytes, size, 4);
  bytes.push_back(le ? 1 : 0);
  return bytes;
}
}

TEST_F(GXFifoTest, MaximumQuadCountTerminatesWithoutOutOfRangeIndices) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  for (const u16 count : {65532, 65533, 65534, 65535}) {
    g_gxState.stateDirty = true;
    decode_fifo(draw(GX_QUADS, count));
    const auto& indices = aurora::gfx::testing::last_pushed_indices();
    ASSERT_EQ(indices.size(), (count / 4) * 6 + (count % 4 == 3 ? 3 : 0));
    for (const auto index : indices) ASSERT_LT(index, count);
  }
}

TEST_F(GXFifoTest, IncompletePrimitivesNeverJoinAcrossDraws) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  decode_fifo(draw(GX_TRIANGLES, 4));
  EXPECT_EQ(aurora::gfx::testing::last_pushed_indices(), (std::vector<u16>{0, 1, 2}));
  decode_fifo(draw(GX_TRIANGLES, 5));
  EXPECT_EQ(aurora::gfx::testing::last_pushed_indices(), (std::vector<u16>{4, 5, 6}));
  const auto before = aurora::gfx::testing::last_pushed_indices();
  decode_fifo(draw(GX_TRIANGLEFAN, 2));
  EXPECT_EQ(aurora::gfx::testing::last_pushed_indices(), before);
}

TEST_F(GXFifoTest, MergeStopsBeforeSixteenBitIndexOverflow) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  decode_fifo(draw(GX_TRIANGLES, 65535));
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 0u);
  EXPECT_EQ(aurora::gfx::testing::last_pushed_indices(), (std::vector<u16>{0, 1, 2}));
}

TEST_F(GXFifoTest, VertexCacheInvalidationBreaksDrawMerging) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  decode_fifo(draw(GX_TRIANGLES, 3));
  decode_fifo({GX_CMD_INVL_VC});
  // Dirty for draws that read arrays on the GPU (BASARA_GX_DECODED_MERGE moves it to arraysDirty).
  EXPECT_TRUE(g_gxState.stateDirty || g_gxState.arraysDirty);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 0u);
}

// BASARA_GX_XF_SAME_CLEAN: a matrix load of the bits already held leaves the next draw free to merge; a new value,
// even one equal as a float (-0.0 against 0.0), keeps it apart.
TEST_F(GXFifoTest, XfLoadOfHeldMatrixKeepsNextDrawMerged) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  const std::vector<f32> mtx{1.f, 0.f, 0.f, 10.f, 0.f, 1.f, 0.f, -20.f, 0.f, 0.f, 1.f, 0.f};
  decode_fifo(xf_load(0x0000, mtx));
  decode_fifo(draw(GX_TRIANGLES, 3));
  ASSERT_FALSE(g_gxState.stateDirty);

  // Equivalence: the reload leaves every byte of the matrix state, which the uniform block is built from, as it was.
  const auto heldMatrices = g_gxState.pnMtx;
  decode_fifo(xf_load(0x0000, mtx));
  EXPECT_FALSE(g_gxState.stateDirty);
  EXPECT_EQ(std::memcmp(&heldMatrices, &g_gxState.pnMtx, sizeof(heldMatrices)), 0);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 1u);

  auto moved = mtx;
  moved[3] = 11.f;
  decode_fifo(xf_load(0x0000, moved));
  EXPECT_TRUE(g_gxState.stateDirty);
  EXPECT_EQ(g_gxState.pnMtx[0].pos.m0.m[3], 11.f);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 1u);

  auto negativeZero = moved;
  negativeZero[1] = -0.f;
  decode_fifo(xf_load(0x0000, negativeZero));
  EXPECT_TRUE(g_gxState.stateDirty);
  EXPECT_TRUE(std::signbit(g_gxState.pnMtx[0].pos.m0.m[1]));

  // Normal matrices (nine words over three rows of four) follow the same rule.
  const std::vector<f32> nrm{1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};
  decode_fifo(xf_load(0x0400, nrm));
  decode_fifo(draw(GX_TRIANGLES, 3));
  decode_fifo(xf_load(0x0400, nrm));
  EXPECT_FALSE(g_gxState.stateDirty);
  auto nrmMoved = nrm;
  nrmMoved[8] = 0.5f;
  decode_fifo(xf_load(0x0400, nrmMoved));
  EXPECT_TRUE(g_gxState.stateDirty);
  EXPECT_EQ(g_gxState.pnMtx[0].nrm.m2.m[2], 0.5f);
}

TEST_F(GXFifoTest, XfLoadOfHeldLightKeepsPreparedLights) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  const std::vector<f32> light{0.f,   0.f,  0.f,   std::bit_cast<f32>(0xFF8040FFu), 1.f, 0.f, 0.f, 1.f,
                               0.f,   0.f,  100.f, 50.f,                           -25.f, 0.f, 0.f, -1.f};
  decode_fifo(xf_load(0x0600, light));
  EXPECT_TRUE(g_gxState.preparedLightsDirty);
  decode_fifo(draw(GX_TRIANGLES, 3));
  g_gxState.preparedLightsDirty = false;

  decode_fifo(xf_load(0x0600, light));
  EXPECT_FALSE(g_gxState.preparedLightsDirty);
  EXPECT_FALSE(g_gxState.stateDirty);

  auto moved = light;
  moved[10] = 101.f;
  decode_fifo(xf_load(0x0600, moved));
  EXPECT_TRUE(g_gxState.preparedLightsDirty);
  EXPECT_TRUE(g_gxState.stateDirty);
  EXPECT_EQ(g_gxState.lights[0].pos[0], 101.f);
}

// BASARA_GX_TLUT_SAME_CLEAN: reloading the palette a slot holds changes nothing; a new version does.
TEST_F(GXFifoTest, PaletteReloadOfHeldPaletteKeepsNextDrawMerged) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  alignas(32) static u16 palette[256]{};
  decode_fifo(tlut_load(1, palette, GX_TL_RGB5A3, 256, 7, 1));
  EXPECT_TRUE(g_gxState.stateDirty);
  decode_fifo(draw(GX_TRIANGLES, 3));

  const auto heldSlot = g_gxState.loadedTluts[1];
  decode_fifo(tlut_load(1, palette, GX_TL_RGB5A3, 256, 7, 1));
  EXPECT_FALSE(g_gxState.stateDirty);
  EXPECT_EQ(std::memcmp(&heldSlot, &g_gxState.loadedTluts[1], sizeof(heldSlot)), 0);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 1u);

  decode_fifo(tlut_load(1, palette, GX_TL_RGB5A3, 256, 7, 2));
  EXPECT_TRUE(g_gxState.stateDirty);
  EXPECT_EQ(g_gxState.loadedTluts[1].tlutDataVersion, 2u);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 1u);

  // A slot an eviction marked no-cache is a change even with the same palette (the load clears the mark).
  g_gxState.loadedTluts[1].set_no_cache(true);
  decode_fifo(tlut_load(1, palette, GX_TL_RGB5A3, 256, 7, 2));
  EXPECT_TRUE(g_gxState.stateDirty);
  EXPECT_FALSE(g_gxState.loadedTluts[1].no_cache());
}

// A rebind keeps a vertex-pulling draw apart and drops the upload of a shorter span at the same base unless
// BASARA_GX_ARRAY_SHRINK_KEEP=1 (off by default).
TEST_F(GXFifoTest, ArrayRebindKeepsVertexPullingDrawsApart) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  alignas(32) static u8 positions[256]{};
  decode_fifo(draw(GX_TRIANGLES, 3));
  ASSERT_FALSE(g_gxState.stateDirty);

  auto& array = g_gxState.arrays[GX_VA_POS];
  array.data = positions;
  array.size = 192;
  array.le = false;
  array.cachedRange = {64, 192};
  array.cachedBytes = 192;
  decode_fifo(array_base(GX_VA_POS, positions, 96));
  EXPECT_EQ(array.size, 96u);
  EXPECT_EQ(array.cachedRange.size, 0u);
  EXPECT_TRUE(g_gxState.stateDirty || g_gxState.arraysDirty);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 0u);
  EXPECT_FALSE(g_gxState.arraysDirty);

  // The same base, size and order again is no rebind at all.
  decode_fifo(array_base(GX_VA_POS, positions, 96));
  EXPECT_FALSE(g_gxState.stateDirty || g_gxState.arraysDirty);
  // A new byte order changes the pipeline.
  decode_fifo(array_base(GX_VA_POS, positions, 96, true));
  EXPECT_TRUE(g_gxState.stateDirty);
}

// BASARA_GX_DECODED_MERGE: draws decoded on the CPU read their arrays when they are decoded, so a rebind or a vertex
// cache invalidation between two of them leaves them free to merge.
TEST_F(GXFifoTest, DecodedDrawsMergeAcrossArrayRebinds) {
  aurora::gfx::testing::use_vertex_input_pipelines(true);
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 12;
  aurora::gfx::testing::use_draw_command_tracking(true);
  alignas(32) static u8 normals[64]{};
  decode_fifo(draw_sized(GX_TRIANGLES, 3, 12));
  ASSERT_FALSE(g_gxState.stateDirty);

  decode_fifo(array_base(GX_VA_NRM, normals, 64, g_gxState.arrays[GX_VA_NRM].le));  // a new base, same order
  EXPECT_FALSE(g_gxState.stateDirty);
  EXPECT_TRUE(g_gxState.arraysDirty);
  decode_fifo(draw_sized(GX_TRIANGLES, 3, 12));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 1u);

  decode_fifo({GX_CMD_INVL_VC});
  decode_fifo(draw_sized(GX_TRIANGLES, 3, 12));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 2u);
  EXPECT_EQ(aurora::gfx::get_last_draw_command<aurora::gx::DrawData>()->vtxCount, 9u);
}

// BASARA_GX_ARRAY_SHRINK_KEEP=1 (off by default, so this runs only when the variable is set): a shorter span at the
// same base keeps an upload whose range nothing wrote since; a write, a longer span or an untracked range drops it.
TEST_F(GXFifoTest, ArrayShrinkKeepNeedsAnUnwrittenUpload) {
  const char* keep = std::getenv("BASARA_GX_ARRAY_SHRINK_KEEP");
  if (keep == nullptr || keep[0] != '1') {
    GTEST_SKIP() << "run with BASARA_GX_ARRAY_SHRINK_KEEP=1";
  }
  static u64 s_generation = 5;
  aurora::g_guestWriteGenerationHook = [](const void*, size_t) -> uint64_t { return s_generation; };
  alignas(32) static u8 positions[256]{};
  auto& array = g_gxState.arrays[GX_VA_POS];
  const auto cache = [&] {
    array.data = positions;
    array.size = 192;
    array.le = false;
    array.cachedRange = {64, 192};
    array.cachedBytes = 192;
    array.cachedGeneration = s_generation;
    g_gxState.stateDirty = false;
    g_gxState.arraysDirty = false;
  };
  cache();
  decode_fifo(array_base(GX_VA_POS, positions, 96));
  EXPECT_EQ(array.size, 96u);
  EXPECT_EQ(array.cachedRange.size, 192u);
  EXPECT_FALSE(g_gxState.stateDirty || g_gxState.arraysDirty);

  // Back up to the span the upload holds: still kept.
  decode_fifo(array_base(GX_VA_POS, positions, 192));
  EXPECT_EQ(array.cachedRange.size, 192u);
  EXPECT_FALSE(g_gxState.stateDirty || g_gxState.arraysDirty);

  // Longer than the upload.
  decode_fifo(array_base(GX_VA_POS, positions, 200));
  EXPECT_EQ(array.cachedRange.size, 0u);
  EXPECT_TRUE(g_gxState.stateDirty || g_gxState.arraysDirty);

  // Written since the upload.
  cache();
  ++s_generation;
  decode_fifo(array_base(GX_VA_POS, positions, 96));
  EXPECT_EQ(array.cachedRange.size, 0u);
  EXPECT_TRUE(g_gxState.stateDirty || g_gxState.arraysDirty);

  // Untracked (no hooks, or a host copy).
  cache();
  aurora::g_guestWriteGenerationHook = nullptr;
  decode_fifo(array_base(GX_VA_POS, positions, 96));
  EXPECT_EQ(array.cachedRange.size, 0u);
  EXPECT_TRUE(g_gxState.stateDirty || g_gxState.arraysDirty);
}

// BASARA_GX_STAT_BATCH: draws counted per call add up to the same totals, and AuroraTakeGxStats hands out each
// draw once.
TEST_F(GXFifoTest, GxStatsCountEachDrawOnce) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  AuroraSetGxStatTiming(true);
  uint64_t processNanos = 0, lockNanos = 0, draws = 0;
  AuroraTakeGxStats(&processNanos, &lockNanos, &draws);
  const uint64_t before = AuroraGxDrawsTotal();
  std::vector<u8> three;
  for (int i = 0; i < 3; ++i) {
    const auto one = draw(GX_TRIANGLES, 3);
    three.insert(three.end(), one.begin(), one.end());
  }
  decode_fifo(three);
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(AuroraGxDrawsTotal() - before, 4u);
  AuroraTakeGxStats(&processNanos, &lockNanos, &draws);
  EXPECT_EQ(draws, 4u);
  AuroraTakeGxStats(&processNanos, &lockNanos, &draws);
  EXPECT_EQ(draws, 0u);
  EXPECT_EQ(processNanos, 0u);
  AuroraSetGxStatTiming(false);
}

TEST_F(GXFifoTest, EqualStrideVertexFormatChangeBreaksDrawMerging) {
  aurora::gfx::testing::use_real_vertex_format_helpers(true);
  g_gxState.vtxDesc[GX_VA_POS] = GX_DIRECT;
  for (const auto format : {GX_VTXFMT0, GX_VTXFMT1}) {
    g_gxState.vtxFmts[format].attrs[GX_VA_POS].cnt = GX_POS_XY;
    g_gxState.vtxFmts[format].attrs[GX_VA_POS].type = GX_U8;
  }
  g_gxState.vtxFmts[GX_VTXFMT1].attrs[GX_VA_POS].frac = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  for (const auto format : {GX_VTXFMT0, GX_VTXFMT1}) {
    auto bytes = draw(GX_TRIANGLES, 3, format);
    bytes.resize(9);
    decode_fifo(bytes);
  }
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 0u);
}

TEST_F(GXFifoTest, SingleExpandedPrimitiveCannotMergeWithTriangles) {
  g_gxState.lastVtxFmt = GX_VTXFMT0;
  g_gxState.lastVtxSize = 1;
  aurora::gfx::testing::use_draw_command_tracking(true);
  decode_fifo(draw(GX_POINTS, 1));
  decode_fifo(draw(GX_TRIANGLES, 3));
  EXPECT_EQ(aurora::gfx::g_mergedDrawCallCount, 0u);
  EXPECT_EQ(aurora::gfx::testing::last_pushed_indices(), (std::vector<u16>{0, 1, 2}));
}

TEST(StagingMapping, RetiredCallbacksCannotPublishAnotherBuffersReadiness) {
  using namespace aurora::gfx;
  StagingMapState state;
  const auto old = state.request();
  EXPECT_EQ(state.request(), 0u);
  state.reset();
  const auto current = state.request();
  EXPECT_FALSE(state.complete(old, BufferMapState::Mapped));
  EXPECT_FALSE(state.complete(old, BufferMapState::Unmapped));
  EXPECT_EQ(state.state(), BufferMapState::Mapping);
  EXPECT_TRUE(state.complete(current, BufferMapState::Mapped));
  EXPECT_FALSE(state.complete(current, BufferMapState::Unmapped));
  EXPECT_EQ(state.state(), BufferMapState::Mapped);
}

TEST(StagingMapping, AsyncCompletionWakesWaiters) {
  using namespace aurora::gfx;
  StagingMapState state;
  const auto generation = state.request();
  std::thread callback([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    state.complete(generation, BufferMapState::Mapped);
  });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (state.state() == BufferMapState::Mapping && std::chrono::steady_clock::now() < deadline)
    state.wait_for_progress();
  callback.join();
  EXPECT_EQ(state.state(), BufferMapState::Mapped);
}

TEST(StagingCapacity, ReservesPaddingAndRejectsOverflow) {
  using namespace aurora::gfx;
  EXPECT_EQ(staging_padded(257, 256), 512u);
  EXPECT_THROW(staging_padded(UINT64_MAX, 256), StagingCapacityError);
  const StagingSizes used{0, 256, 0, 0}, demand{0, 256, 0, 0}, tail{0, 3840, 0, 0};
  EXPECT_TRUE(staging_fits(used, demand, tail, {4, 4352, 4, 4}));
  EXPECT_FALSE(staging_fits(used, demand, tail, {4, 4351, 4, 4}));
  EXPECT_FALSE(staging_fits({UINT64_MAX, 0, 0, 0}, {1, 0, 0, 0}, {},
                            {UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX}));
}

TEST(FrameInterpolationContract, IdenticalMeshesInDifferentViewportsDoNotShareHistory) {
  using namespace aurora;
  const auto savedViewport = gx::g_gxState.logicalViewport;
  constexpr size_t positionOffset = sizeof(Mat4x4<float>);
  constexpr size_t normalOffset = positionOffset + gx::MaxPnMtx * sizeof(Mat3x4<float>);
  constexpr size_t uniformSize = normalOffset + gx::MaxPnMtx * sizeof(Mat3x4<float>);
  const gx::FrameInterpolationDrawIdentity identity{0x1234, 0x5678, 0x9abc, 0xdef0};
  const Mat4x4<float> projection{};
  const auto record = [&](float x, std::array<uint8_t, uniformSize>& source) {
    gx::g_gxState.pnMtx[0].pos = {{1.f, 0.f, 0.f, x}, {0.f, 1.f, 0.f, 0.f}, {0.f, 0.f, 1.f, 0.f}};
    gx::g_gxState.pnMtx[0].nrm = {{1.f, 0.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}, {0.f, 0.f, 1.f, 0.f}};
    std::memcpy(source.data() + positionOffset, &gx::g_gxState.pnMtx[0].pos, sizeof(Mat3x4<float>));
    std::memcpy(source.data() + normalOffset, &gx::g_gxState.pnMtx[0].nrm, sizeof(Mat3x4<float>));
    return gx::record_interpolation_draw(identity, projection, 1, {
        .sourceUniformData = source.data(), .uniformSize = source.size(), .projectionOffset = 0,
        .positionOffset = positionOffset, .normalOffset = normalOffset, .currentMatrix = 0,
        .indexedMatrices = true});
  };
  gx::set_frame_interpolation_fps(0);
  gx::begin_frame_interpolation();
  gx::set_frame_interpolation_fps(120);
  gx::g_gxState.logicalViewport = {0.f, 0.f, 640.f, 240.f, 0.f, 1.f};
  std::array<uint8_t, uniformSize> previous{};
  gx::begin_frame_interpolation();
  record(0.f, previous);
  gx::finalize_frame_interpolation();
  gfx::testing::reset_uniform_allocations();
  gx::g_gxState.logicalViewport.top = 240.f;
  std::array<uint8_t, uniformSize> current{};
  gx::begin_frame_interpolation();
  const auto ranges = record(20.f, current);
  const auto expected = current;
  gx::finalize_frame_interpolation();
  EXPECT_EQ(current, expected);
  if (ranges[0].size) {
    const auto& duplicate = gfx::testing::uniform_allocation(ranges[0].offset);
    ASSERT_EQ(duplicate.size(), expected.size());
    EXPECT_EQ(std::memcmp(duplicate.data(), expected.data(), expected.size()), 0);
  }
  gx::g_gxState.logicalViewport = savedViewport;
  gx::set_frame_interpolation_fps(0);
  gx::begin_frame_interpolation();
}
