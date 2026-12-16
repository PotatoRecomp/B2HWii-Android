// The translated functions func_8016574C and func_801657C4, verbatim from the generated shard
// (generated/build_shards/base_common/shard_2604566a882e6d5b9ef00acf.cpp of the opt/phase1 build, translator
// output of 2026-12-15), renamed only. tools/b-skin-test runs them as the reference: once on all vertices, and
// once after the hook (hle/basara_skinning.cpp) has done its part, as MKW_STATIC_TRANSLATED_CALL does.

static void Translated_8016574C(CpuContext* MKW_RESTRICT ctx)
{
    uint32_t cr0_0 = 0;
    uint32_t r3_psq_addr_0 = 0;
    uint32_t r3_psq_addr_1 = 0;
    uint32_t r3_psq_addr_2 = 0;
    uint32_t r3_psq_tmp_0 = 0;
    uint32_t r3_psq_tmp_1 = 0;
    uint32_t r3_psq_tmp_2 = 0;
    uint32_t r5_psq_ea_0 = 0;
    uint32_t r5_psq_ea_1 = 0;
    uint32_t r5_psq_ea_2 = 0;
    uint32_t r5_psq_tmp_0 = 0;
    uint32_t r5_psq_tmp_1 = 0;
    uint32_t r5_psq_tmp_2 = 0;
    uint32_t r7_psq_tmp_0 = 0;
    uint32_t r7_psq_tmp_1 = 0;
    uint32_t r7_psq_tmp_2 = 0;
    uint32_t r7_psq_tmp_3 = 0;
    uint32_t r7_psq_tmp_4 = 0;
    uint32_t r7_psq_tmp_5 = 0;
    uint32_t r7_psq_tmp_6 = 0;
    uint32_t r7_psq_tmp_7 = 0;

    uint32_t r3 = ctx->gpr[3];
    uint32_t r4 = ctx->gpr[4];
    uint32_t r5 = ctx->gpr[5];
    uint32_t r6 = ctx->gpr[6];
    uint32_t r7 = ctx->gpr[7];
    uint32_t r8 = ctx->gpr[8];
    uint32_t r9 = ctx->gpr[9];
    PPC_FPR f0 = ctx->fpr[0];
    PPC_FPR f1 = ctx->fpr[1];
    PPC_FPR f2 = ctx->fpr[2];
    PPC_FPR f3 = ctx->fpr[3];
    PPC_FPR f4 = ctx->fpr[4];
    PPC_FPR f5 = ctx->fpr[5];
    PPC_FPR f8 = ctx->fpr[8];
    PPC_FPR f9 = ctx->fpr[9];
    PPC_FPR f12 = ctx->fpr[12];
    PPC_FPR f13 = ctx->fpr[13];
    uint32_t cr = ctx->cr;
    uint32_t ctr = ctx->ctr;
    uint32_t xer = ctx->xer;

    [[maybe_unused]] uint32_t mkw_gqr0 = ctx->gqr[0];
    [[maybe_unused]] uint32_t mkw_gqr6 = ctx->gqr[6];

    goto loc_8016574C;

loc_8016574C:
{
    ctr = r6;
    r8 = 25600;
    // dcbt @ 0x80165754 (no-op)
    r9 = -1;
    f0.d = PPC_PsFromScalarInline(f0.d);
    f1.d = PPC_PsFromScalarInline(f1.d);
    f2.d = PPC_PsFromScalarInline(f2.d);
    f3.d = PPC_PsFromScalarInline(f3.d);
    f4.d = PPC_PsFromScalarInline(f4.d);
    f5.d = PPC_PsFromScalarInline(f5.d);
}

loc_8016575C:
{
    r7 = MemoryInline::FlatRead16((r3 + 6));
    SetCRResident(cr, xer, 0, static_cast<uint32_t>(r7), static_cast<uint32_t>(r9));
}

loc_80165764:
{
    if (((cr & 0x20000000u) != 0)) {
        goto loc_8016578C;
    }
}

loc_80165768:
{
    r9 = (r7 + 0);
    r7 = (r7 * 48);
    r7 = (r7 + r4);
    // psq_load w=0 quant=0 (using PPC_PsqL)
    PpcSetPairedFprInline(f0, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_2 = (r7 + 8);
    PpcSetPairedFprInline(f1, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_2));
    // psq_load w=0 quant=0 (using PPC_PsqL)
    r7_psq_tmp_3 = (r7 + 12);
    PpcSetPairedFprInline(f2, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_3));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_4 = (r7 + 20);
    PpcSetPairedFprInline(f3, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_4));
    // psq_load w=0 quant=0 (using PPC_PsqL)
    r7_psq_tmp_5 = (r7 + 24);
    PpcSetPairedFprInline(f4, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_5));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_6 = (r7 + 32);
    PpcSetPairedFprInline(f5, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_6));
}

loc_8016578C:
{
    // psq_load w=0 quant=6 (using PPC_PsqL)
    r3_psq_addr_2 = (r3 + 0);
    PpcSetPairedFprInline(f8, PPC_PsqLGqrInline<0u, 6u>(ctx, mkw_gqr6, r3_psq_addr_2));
    r3 = r3_psq_addr_2;
    // psq_load w=1 quant=6 (using PPC_PsqL)
    r3_psq_tmp_2 = (r3 + 4);
    PpcSetPairedFprInline(f9, PPC_PsqLGqrInline<1u, 6u>(ctx, mkw_gqr6, r3_psq_tmp_2));
    PpcSetPairedFprInline(f12, PPC_PsMulInline(f0.d, f8.d));
    PpcSetPairedFprInline(f13, PPC_PsMulInline(f1.d, f8.d));
    PpcSetPairedFprInline(f12, PPC_PsMadds1Inline(f2.d, f8.d, f12.d));
    PpcSetPairedFprInline(f13, PPC_PsMadds1Inline(f3.d, f8.d, f13.d));
    PpcSetPairedFprInline(f12, PPC_PsMadds0Inline(f4.d, f9.d, f12.d));
    PpcSetPairedFprInline(f13, PPC_PsMadds0Inline(f5.d, f9.d, f13.d));
    // psq_store w=0 quant=6 (using PPC_PsqSt)
    r5_psq_ea_2 = (r5 + 0);
    PPC_PsqStGqrInline<0u, 6u>(ctx, mkw_gqr6, r5_psq_ea_2, f12.d);
    r5 = r5_psq_ea_2;
    // psq_store w=1 quant=6 (using PPC_PsqSt)
    r5_psq_tmp_2 = (r5 + 4);
    PPC_PsqStGqrInline<1u, 6u>(ctx, mkw_gqr6, r5_psq_tmp_2, f13.d);
    r3 = (r3 + 8);
    r5 = (r5 + 6);
    ctr = (ctr + -1);
    if ((ctr != 0)) {
        goto loc_8016575C;
    }
}

loc_801657C0:
{
    ctx->gpr[3] = r3;
    ctx->gpr[5] = r5;
    ctx->gpr[7] = r7;
    ctx->gpr[8] = r8;
    ctx->gpr[9] = r9;
    ctx->fpr[0] = f0;
    ctx->fpr[1] = f1;
    ctx->fpr[2] = f2;
    ctx->fpr[3] = f3;
    ctx->fpr[4] = f4;
    ctx->fpr[5] = f5;
    ctx->fpr[8] = f8;
    ctx->fpr[9] = f9;
    ctx->fpr[12] = f12;
    ctx->fpr[13] = f13;
    ctx->cr = cr;
    ctx->ctr = ctr;
    return;
}

}


static void Translated_801657C4(CpuContext* MKW_RESTRICT ctx)
{
    uint32_t cr0_0 = 0;
    uint32_t r3_psq_tmp_0 = 0;
    uint32_t r3_psq_tmp_1 = 0;
    uint32_t r3_psq_tmp_2 = 0;
    uint32_t r5_psq_tmp_0 = 0;
    uint32_t r5_psq_tmp_1 = 0;
    uint32_t r5_psq_tmp_2 = 0;
    uint32_t r7_psq_tmp_0 = 0;
    uint32_t r7_psq_tmp_1 = 0;
    uint32_t r7_psq_tmp_2 = 0;
    uint32_t r7_psq_tmp_3 = 0;
    uint32_t r7_psq_tmp_4 = 0;
    uint32_t r7_psq_tmp_5 = 0;
    uint32_t r7_psq_tmp_6 = 0;
    uint32_t r7_psq_tmp_7 = 0;
    uint32_t r7_psq_tmp_8 = 0;
    uint32_t r7_psq_tmp_9 = 0;

    uint32_t r3 = ctx->gpr[3];
    uint32_t r4 = ctx->gpr[4];
    uint32_t r5 = ctx->gpr[5];
    uint32_t r6 = ctx->gpr[6];
    uint32_t r7 = ctx->gpr[7];
    uint32_t r8 = ctx->gpr[8];
    uint32_t r9 = ctx->gpr[9];
    PPC_FPR f0 = ctx->fpr[0];
    PPC_FPR f1 = ctx->fpr[1];
    PPC_FPR f2 = ctx->fpr[2];
    PPC_FPR f3 = ctx->fpr[3];
    PPC_FPR f4 = ctx->fpr[4];
    PPC_FPR f5 = ctx->fpr[5];
    PPC_FPR f6 = ctx->fpr[6];
    PPC_FPR f7 = ctx->fpr[7];
    PPC_FPR f8 = ctx->fpr[8];
    PPC_FPR f9 = ctx->fpr[9];
    PPC_FPR f12 = ctx->fpr[12];
    PPC_FPR f13 = ctx->fpr[13];
    uint32_t cr = ctx->cr;
    uint32_t ctr = ctx->ctr;
    uint32_t xer = ctx->xer;

    [[maybe_unused]] uint32_t mkw_gqr0 = ctx->gqr[0];

    goto loc_801657C4;

loc_801657C4:
{
    ctr = r6;
    r8 = 25600;
    // dcbt @ 0x801657CC (no-op)
    r9 = -1;
    f0.d = PPC_PsFromScalarInline(f0.d);
    f1.d = PPC_PsFromScalarInline(f1.d);
    f2.d = PPC_PsFromScalarInline(f2.d);
    f3.d = PPC_PsFromScalarInline(f3.d);
    f4.d = PPC_PsFromScalarInline(f4.d);
    f5.d = PPC_PsFromScalarInline(f5.d);
    f6.d = PPC_PsFromScalarInline(f6.d);
    f7.d = PPC_PsFromScalarInline(f7.d);
}

loc_801657D4:
{
    r7 = MemoryInline::FlatRead32((r3 + 12));
    SetCRResident(cr, xer, 0, static_cast<uint32_t>(r7), static_cast<uint32_t>(r9));
}

loc_801657DC:
{
    if (((cr & 0x20000000u) != 0)) {
        goto loc_8016580C;
    }
}

loc_801657E0:
{
    r9 = (r7 + 0);
    r7 = (r7 * 48);
    r7 = (r7 + r4);
    // psq_load w=0 quant=0 (using PPC_PsqL)
    PpcSetPairedFprInline(f0, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_2 = (r7 + 8);
    PpcSetPairedFprInline(f1, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_2));
    // psq_load w=0 quant=0 (using PPC_PsqL)
    r7_psq_tmp_3 = (r7 + 12);
    PpcSetPairedFprInline(f2, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_3));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_4 = (r7 + 20);
    PpcSetPairedFprInline(f3, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_4));
    // psq_load w=0 quant=0 (using PPC_PsqL)
    r7_psq_tmp_5 = (r7 + 24);
    PpcSetPairedFprInline(f4, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_5));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_6 = (r7 + 32);
    PpcSetPairedFprInline(f5, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_6));
    // psq_load w=0 quant=0 (using PPC_PsqL)
    r7_psq_tmp_7 = (r7 + 36);
    PpcSetPairedFprInline(f6, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_7));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r7_psq_tmp_8 = (r7 + 44);
    PpcSetPairedFprInline(f7, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r7_psq_tmp_8));
}

loc_8016580C:
{
    // psq_load w=0 quant=0 (using PPC_PsqL)
    PpcSetPairedFprInline(f8, PPC_PsqLGqrInline<0u, 0u>(ctx, mkw_gqr0, r3));
    // psq_load w=1 quant=0 (using PPC_PsqL)
    r3_psq_tmp_2 = (r3 + 8);
    PpcSetPairedFprInline(f9, PPC_PsqLGqrInline<1u, 0u>(ctx, mkw_gqr0, r3_psq_tmp_2));
    PpcSetPairedFprInline(f12, PPC_PsMadds0Inline(f0.d, f8.d, f6.d));
    PpcSetPairedFprInline(f13, PPC_PsMadds0Inline(f1.d, f8.d, f7.d));
    PpcSetPairedFprInline(f12, PPC_PsMadds1Inline(f2.d, f8.d, f12.d));
    PpcSetPairedFprInline(f13, PPC_PsMadds1Inline(f3.d, f8.d, f13.d));
    PpcSetPairedFprInline(f12, PPC_PsMadds0Inline(f4.d, f9.d, f12.d));
    PpcSetPairedFprInline(f13, PPC_PsMadds0Inline(f5.d, f9.d, f13.d));
    // psq_store w=0 quant=0 (using PPC_PsqSt)
    PPC_PsqStGqrInline<0u, 0u>(ctx, mkw_gqr0, r5, f12.d);
    // psq_store w=1 quant=0 (using PPC_PsqSt)
    r5_psq_tmp_2 = (r5 + 8);
    PPC_PsqStGqrInline<1u, 0u>(ctx, mkw_gqr0, r5_psq_tmp_2, f13.d);
    r3 = (r3 + 16);
    r5 = (r5 + 12);
    ctr = (ctr + -1);
    if ((ctr != 0)) {
        goto loc_801657D4;
    }
}

loc_80165840:
{
    ctx->gpr[3] = r3;
    ctx->gpr[5] = r5;
    ctx->gpr[7] = r7;
    ctx->gpr[8] = r8;
    ctx->gpr[9] = r9;
    ctx->fpr[0] = f0;
    ctx->fpr[1] = f1;
    ctx->fpr[2] = f2;
    ctx->fpr[3] = f3;
    ctx->fpr[4] = f4;
    ctx->fpr[5] = f5;
    ctx->fpr[6] = f6;
    ctx->fpr[7] = f7;
    ctx->fpr[8] = f8;
    ctx->fpr[9] = f9;
    ctx->fpr[12] = f12;
    ctx->fpr[13] = f13;
    ctx->cr = cr;
    ctx->ctr = ctr;
    return;
}

}
