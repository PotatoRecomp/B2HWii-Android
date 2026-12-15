#pragma once
// Included by abi_bridge.h after KnownGuardFreeNativeCpuCall: the typed natives a translated call
// reaches with a plain call (InvokeDirectCpu), without the registry lookup, the r14-r31 copy and the
// thread-local scopes a native call otherwise pays (TryDispatchResolvedCpuTarget). The list is
// SB3Utage's (45be074, same runtime): natives whose code reads only its arguments, writes only r3, and
// never runs guest code, switches guest threads or needs the context scope. Each one's body here is
// SB3Utage's, or a subset of it (GXLoadTexObj without the GX-6 fast path, GXSetProjection and
// GXSetViewport without the Hor+ widening), checked 2026-12-15. Keyed to Basara's addresses (the
// PPC_NATIVE_OVERRIDE lines), in order of direct call sites in the translated code (the comments);
// GXSetZScaleOffset and GXSetVtxDescv have no Basara call site and are left out. Left out as in
// SB3Utage: OSGetTime, OSLockMutex, OSUnlockMutex and OSRestoreInterrupts (preemption safe points),
// GXBegin and the FIFO writes (they pump retraces, alarms and audio), GXCallDisplayList, the
// draw-sync and copy calls, the DSP mail and AI DMA calls. Arguments as AbiTrampoline::LoadArgument
// takes them: integers from r3 up (the ninth from the caller's stack), floats from f1 up.
// BASARA_LEAF_NATIVES=0 sends them back through the registry.
// Basara's own additions, from the PGO profile of 2026-12-15: OSDisableInterrupts (59 million calls
// through the registry; it flips the interrupt flag and the current OSContext's mode bit and never
// switches threads, unlike OSRestoreInterrupts, which services pending interrupts: see below),
// and three that take the context: BasaraAngleWrap_HLE_802bf564 (hle/basara_angle.cpp, 42 million
// calls; reads f1, writes f0-f3), Memcpy_HLE_80004338 (hle/c_string.cpp; also sets the scratch
// registers the guest's loop leaves: r0, r4-r6, cr0, XER[CA]) and Sqrt_HLE_803952ec (hle/c_math.cpp;
// reads and writes f1, and runs the translated sqrt, translated code that only computes, for the
// inputs it leaves to the guest). Then OSRestoreInterrupts (59 million calls): the flag and mode bit
// here, and on the few calls that pump retraces, alarms and audio, the registry path's guard and
// scope around the pump (OS__RestoreInterrupts_Leaf_8035ff64, hle/os/os_interrupt.cpp); and OSGetTime
// (9 million calls; it reads the time base into r3/r4). Basara has no preemption at either (SB3Utage
// added it in 0fc74c6, the reason they stay out there). And sin and cos (186 and 177 million calls;
// Sin_Leaf_80394f3c/Cos_Leaf_80394b30, hle/c_math.cpp: f1 in, f1 out, the guest's own code on a scratch
// copy of the context for the reductions they leave to it).
// From the GX-thread round (2026-12-15 POCO F4 profile, calls through the registry a frame):
// GXGetProjectionv (417) and GXGetViewportv (60), which copy the HLE's projection and viewport into
// the caller's array, and GXLoadNrmMtxImm (GXLoadPosMtxImm's twin for the normal matrix).

extern "C" {
void DCStoreRangeNoSync_801a16b8(uint32_t, uint32_t);
void GX__ClearVtxDesc_8016dc34();
void GX__LoadTexObj_80170f2c(uint32_t, uint32_t);
void GX__SetArray_8016e32c(uint32_t, uint32_t, uint32_t);
void PPCSync_8012e59c();
void GX__SetProjection_8017301c(uint32_t, uint32_t);
void GX__InitTexObjLOD_80170a4c(uint32_t, uint32_t, uint32_t, float, float, float, uint32_t, uint32_t, uint32_t);
void GX__LoadPosMtxImm_8017310c(uint32_t, uint32_t);
void GX__SetScissor_80173430(uint32_t, uint32_t, uint32_t, uint32_t);
void DCFlushRangeNoSync_801a168c(uint32_t, uint32_t);
void GX__SetViewport_801733b4(float, float, float, float, float, float);
void GX__SetAlphaCompare_80172088(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__InitTlutObj_80170f80(uint32_t, uint32_t, uint32_t, uint32_t);
void GX__LoadTlut_80170fa8(uint32_t, uint32_t);
void GX__InitTexObjCI_80170a04(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void DCFlushRange_801a162c(uint32_t, uint32_t);
void GX__LoadTexMtxImm_80173234(uint32_t, uint32_t, uint32_t);
void DCInvalidateRange_801a1600(uint32_t, uint32_t);
void GX__SetZCompLoc_80172858(uint32_t);
void GX__SetTevSwapModeTable_8017200c(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__InitTexObj_801707f8(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetTevKColorSel_80171f30(uint32_t, uint32_t);
void GX__SetTevKAlphaSel_80171f80(uint32_t, uint32_t);
void GX__SetTevColorIn_80171ce0(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetTevAlphaIn_80171d20(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetTevOrder_8017214c(uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetTevSwapMode_80171fd0(uint32_t, uint32_t, uint32_t);
void GX__SetTevColorOp_80171d60(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetTevAlphaOp_80171db8(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetTevDirect_80171b58(uint32_t);
void GX__SetNumTevStages_801722a8(uint32_t);
void GX__SetNumIndStages_80171b38(uint32_t);
void GX__SetColorUpdate_801727cc(uint32_t);
void GX__SetAlphaUpdate_801727f8(uint32_t);
void GX__SetBlendMode_8017277c(uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetChanAmbColor_Basara(uint32_t, uint32_t);
void GX__SetChanMatColor_Basara(uint32_t, uint32_t);
void GX__SetChanCtrl_80170570(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
int32_t Strcmp_HLE_802e1ab4(uint32_t, uint32_t);
void GX__SetZMode_80172824(uint32_t, uint32_t, uint32_t);
void GX__InvalidateTexAll_80171110();
void GX__SetTexCoordGen2_8016e37c(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void GX__SetCurrentMtx_80173214(uint32_t);
void GX__SetNumTexGens_8016e5a4(uint32_t);
void GX__SetNumChans_8017054c(uint32_t);
void GX__SetVtxAttrFmtv_8016de08(uint32_t, uint32_t);
void GX__LoadLightObjImm_80170320(uint32_t, uint32_t);
void GX__SetCullMode_8016f3b8(uint32_t);
void Sqrt_HLE_803952ec(CpuContext*);
void Memcpy_HLE_80004338(CpuContext*);
int32_t OS__DisableInterrupts_801a65ac();
void BasaraAngleWrap_HLE_802bf564(CpuContext*);
void GX__GetProjectionv_801730cc(uint32_t);
void GX__GetViewportv_801733e0(uint32_t);
void GX__LoadNrmMtxImm_80173188(uint32_t, uint32_t);
void OS__RestoreInterrupts_Leaf_8035ff64(CpuContext*);
void OS__GetTime_HLE(CpuContext*);
void Sin_Leaf_80394f3c(CpuContext*);
void Cos_Leaf_80394b30(CpuContext*);
}

#define MKW_GUARD_FREE_NATIVE(addr, invoke)                       \
    template <>                                                   \
    struct KnownGuardFreeNativeCpuCall<0x##addr##u> {             \
        static constexpr bool kAvailable = true;                  \
        static inline void Invoke(CpuContext* c) { invoke }       \
    };

MKW_GUARD_FREE_NATIVE(8035FF64, OS__RestoreInterrupts_Leaf_8035ff64(c);)  // 798 call sites
MKW_GUARD_FREE_NATIVE(8035FF3C, c->gpr[3] = static_cast<uint32_t>(OS__DisableInterrupts_801a65ac());)  // 648 call sites
MKW_GUARD_FREE_NATIVE(80004338, Memcpy_HLE_80004338(c);)  // 528 call sites
MKW_GUARD_FREE_NATIVE(802BF564, BasaraAngleWrap_HLE_802bf564(c);)  // 351 call sites
MKW_GUARD_FREE_NATIVE(80394F3C, Sin_Leaf_80394f3c(c);)  // 162 call sites
MKW_GUARD_FREE_NATIVE(80394B30, Cos_Leaf_80394b30(c);)  // 154 call sites
MKW_GUARD_FREE_NATIVE(80384738, GX__SetTevOrder_8017214c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]));)  // 79 call sites
MKW_GUARD_FREE_NATIVE(8035BE7C, DCFlushRange_801a162c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 45 call sites
MKW_GUARD_FREE_NATIVE(80382E34, GX__SetChanCtrl_80170570(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]), static_cast<uint32_t>(c->gpr[9]));)  // 45 call sites
MKW_GUARD_FREE_NATIVE(80384894, GX__SetNumTevStages_801722a8(static_cast<uint32_t>(c->gpr[3]));)  // 43 call sites
MKW_GUARD_FREE_NATIVE(8035BE50, DCInvalidateRange_801a1600(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 42 call sites
MKW_GUARD_FREE_NATIVE(80380C78, GX__ClearVtxDesc_8016dc34();)  // 38 call sites
MKW_GUARD_FREE_NATIVE(803810E0, GX__SetTexCoordGen2_8016e37c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]));)  // 38 call sites
MKW_GUARD_FREE_NATIVE(803952EC, Sqrt_HLE_803952ec(c);)  // 38 call sites
MKW_GUARD_FREE_NATIVE(80363BF0, OS__GetTime_HLE(c);)  // 38 call sites
MKW_GUARD_FREE_NATIVE(803835F8, GX__LoadTexObj_80170f2c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 34 call sites
MKW_GUARD_FREE_NATIVE(80381090, GX__SetArray_8016e32c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]));)  // 33 call sites
MKW_GUARD_FREE_NATIVE(80381308, GX__SetNumTexGens_8016e5a4(static_cast<uint32_t>(c->gpr[3]));)  // 32 call sites
MKW_GUARD_FREE_NATIVE(803842CC, GX__SetTevColorIn_80171ce0(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]));)  // 31 call sites
MKW_GUARD_FREE_NATIVE(8038430C, GX__SetTevAlphaIn_80171d20(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]));)  // 31 call sites
MKW_GUARD_FREE_NATIVE(80382E10, GX__SetNumChans_8017054c(static_cast<uint32_t>(c->gpr[3]));)  // 31 call sites
MKW_GUARD_FREE_NATIVE(8035BF08, DCStoreRangeNoSync_801a16b8(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 26 call sites
MKW_GUARD_FREE_NATIVE(8038434C, GX__SetTevColorOp_80171d60(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]));)  // 25 call sites
MKW_GUARD_FREE_NATIVE(803843A4, GX__SetTevAlphaOp_80171db8(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]));)  // 25 call sites
MKW_GUARD_FREE_NATIVE(803845F8, GX__SetTevSwapModeTable_8017200c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]));)  // 17 call sites
MKW_GUARD_FREE_NATIVE(8038F228, c->gpr[3] = static_cast<uint32_t>(Strcmp_HLE_802e1ab4(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4])));)  // 16 call sites
MKW_GUARD_FREE_NATIVE(80383674, GX__LoadTlut_80170fa8(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 15 call sites
MKW_GUARD_FREE_NATIVE(80384144, GX__SetTevDirect_80171b58(static_cast<uint32_t>(c->gpr[3]));)  // 14 call sites
MKW_GUARD_FREE_NATIVE(80384C08, GX__SetBlendMode_8017277c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]));)  // 14 call sites
MKW_GUARD_FREE_NATIVE(80383310, GX__InitTexObjLOD_80170a4c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<float>(c->fpr[1].d), static_cast<float>(c->fpr[2].d), static_cast<float>(c->fpr[3].d), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]));)  // 13 call sites
MKW_GUARD_FREE_NATIVE(803830BC, GX__InitTexObj_801707f8(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]), static_cast<uint32_t>(c->gpr[9]), static_cast<uint32_t>(c->gpr[10]));)  // 13 call sites
MKW_GUARD_FREE_NATIVE(80384124, GX__SetNumIndStages_80171b38(static_cast<uint32_t>(c->gpr[3]));)  // 13 call sites
MKW_GUARD_FREE_NATIVE(803845BC, GX__SetTevSwapMode_80171fd0(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]));)  // 12 call sites
MKW_GUARD_FREE_NATIVE(8038364C, GX__InitTlutObj_80170f80(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]));)  // 11 call sites
MKW_GUARD_FREE_NATIVE(803832C8, GX__InitTexObjCI_80170a04(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]), static_cast<uint32_t>(c->gpr[8]), static_cast<uint32_t>(c->gpr[9]), static_cast<uint32_t>(c->gpr[10]), static_cast<uint32_t>(Memory::Read32(c->gpr[1] + 8u)));)  // 11 call sites
MKW_GUARD_FREE_NATIVE(803852B4, GX__LoadTexMtxImm_80173234(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]));)  // 10 call sites
MKW_GUARD_FREE_NATIVE(803837DC, GX__InvalidateTexAll_80171110();)  // 10 call sites
MKW_GUARD_FREE_NATIVE(8035BEDC, DCFlushRangeNoSync_801a168c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 7 call sites
MKW_GUARD_FREE_NATIVE(80382D38, GX__SetChanMatColor_Basara(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 7 call sites
MKW_GUARD_FREE_NATIVE(803851EC, GX__LoadPosMtxImm_8017310c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 6 call sites
MKW_GUARD_FREE_NATIVE(80385474, GX__SetScissor_80173430(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]));)  // 6 call sites
MKW_GUARD_FREE_NATIVE(803853F8, GX__SetViewport_801733b4(static_cast<float>(c->fpr[1].d), static_cast<float>(c->fpr[2].d), static_cast<float>(c->fpr[3].d), static_cast<float>(c->fpr[4].d), static_cast<float>(c->fpr[5].d), static_cast<float>(c->fpr[6].d));)  // 6 call sites
MKW_GUARD_FREE_NATIVE(80384674, GX__SetAlphaCompare_80172088(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]), static_cast<uint32_t>(c->gpr[6]), static_cast<uint32_t>(c->gpr[7]));)  // 6 call sites
MKW_GUARD_FREE_NATIVE(803820F4, GX__SetCullMode_8016f3b8(static_cast<uint32_t>(c->gpr[3]));)  // 6 call sites
MKW_GUARD_FREE_NATIVE(8038451C, GX__SetTevKColorSel_80171f30(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 5 call sites
MKW_GUARD_FREE_NATIVE(80385294, GX__SetCurrentMtx_80173214(static_cast<uint32_t>(c->gpr[3]));)  // 5 call sites
MKW_GUARD_FREE_NATIVE(803850FC, GX__SetProjection_8017301c(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 4 call sites
MKW_GUARD_FREE_NATIVE(8038456C, GX__SetTevKAlphaSel_80171f80(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 4 call sites
MKW_GUARD_FREE_NATIVE(80382C60, GX__SetChanAmbColor_Basara(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 4 call sites
MKW_GUARD_FREE_NATIVE(80384C84, GX__SetAlphaUpdate_801727f8(static_cast<uint32_t>(c->gpr[3]));)  // 3 call sites
MKW_GUARD_FREE_NATIVE(80384CB0, GX__SetZMode_80172824(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]), static_cast<uint32_t>(c->gpr[5]));)  // 3 call sites
MKW_GUARD_FREE_NATIVE(80384CE4, GX__SetZCompLoc_80172858(static_cast<uint32_t>(c->gpr[3]));)  // 2 call sites
MKW_GUARD_FREE_NATIVE(80384C58, GX__SetColorUpdate_801727cc(static_cast<uint32_t>(c->gpr[3]));)  // 2 call sites
MKW_GUARD_FREE_NATIVE(80382BE4, GX__LoadLightObjImm_80170320(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 2 call sites
MKW_GUARD_FREE_NATIVE(803851AC, GX__GetProjectionv_801730cc(static_cast<uint32_t>(c->gpr[3]));)  // 2 call sites
MKW_GUARD_FREE_NATIVE(80385424, GX__GetViewportv_801733e0(static_cast<uint32_t>(c->gpr[3]));)  // 2 call sites
MKW_GUARD_FREE_NATIVE(8038523C, GX__LoadNrmMtxImm_80173188(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 2 call sites
MKW_GUARD_FREE_NATIVE(803599B4, PPCSync_8012e59c();)  // 1 call site
MKW_GUARD_FREE_NATIVE(80380E4C, GX__SetVtxAttrFmtv_8016de08(static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(c->gpr[4]));)  // 1 call site

#undef MKW_GUARD_FREE_NATIVE
