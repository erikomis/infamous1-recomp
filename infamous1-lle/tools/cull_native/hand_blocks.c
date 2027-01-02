/* hand_blocks.c -- blocks of cn_walk_gen() written by hand (tools/cull_native/gen.py reads this; it is not compiled
 * on its own). Each `//@block LABEL` replaces the merged walker's block of that address:
 *   core        part of the function's shape (always in); the others are optimisations (--no-hand leaves them out)
 *   uses=       what the block reads of the function's variables, defs= what it always writes (KEEP: r1, r3,
 *               r80-r108; WAIT: r6, r7, r13, r16, r43), succ= the blocks it jumps to, fall: it can fall through.
 * A hand block must leave r1, r3, r80-r108 and local store as its slice does. */

//@block 04D98 core uses=r2,KEEP succ=05040,05088,051A8,051F0,05310,05334,053B4,05460,0548C,055B0,05870,0593C,05A58,04DD8
    /* bi $r2: the handler the program's jump table (read from local store in 0x4D70) names */
    const uint32_t cn_t = spr_w0(r2);
    switch (cn_t & 0x3FFFCu) {
    case 0x05040: goto L_05040;
    case 0x05088: goto L_05088;
    case 0x051A8: goto L_051A8;
    case 0x051F0: goto L_051F0;
    case 0x05310: goto L_05310;
    case 0x05334: goto L_05334;
    case 0x053B4: goto L_053B4;
    case 0x05460: goto L_05460;
    case 0x0548C: goto L_0548C;
    case 0x055B0: goto L_055B0;
    case 0x05870: goto L_05870;
    case 0x0593C: goto L_0593C;
    case 0x05A58: goto L_05A58;
    case 0x04DD8: goto L_04DD8;         /* the table's own entries 8 and 9 (the merged walker leaves for these) */
    default: break; }
    CN_SPILL_KEEP();
    ctx->gpr[2] = spr_u(r2);
    cn_odd_target(cn_t);
    ctx->pc = cn_t; g_spu_trampoline_fn = spu_indirect_branch; return SPR_TRAMP;

//@block 05008 core uses=KEEP,WAIT defs=r3,r43 succ=05028
    /* bid to 0x5010; region_05010: the tag wait; bie to 0x5028 */
    ctx->int_enable = 0;
    if (SPR_UNLIKELY(ctx->irq_saved || (ctx->int_enable && (spu_ev_get(ctx) & ctx->event_mask)))) {
        CN_SPILL_KEEP(); CN_SPILL_WAIT();
        ctx->gpr[2] = spr_u(spr_splat(0x5010u));
        ctx->pc = 0x5010; g_spu_trampoline_fn = spu_indirect_branch; return SPR_TRAMP; }
    ctx->mfc_tag_mask = spr_w0(r6);
    spr_csr(csr);
    spu_wrch(ctx, MFC_WrTagUpdate, spr_u(spr_s(spr_w0(r16))));
    r43 = spr_tag_status(ctx, csr);
    spr_csr(SPR_CSR_RZ);
    ctx->int_enable = 1;
    r3 = spr_splat(0x5028u);
    if (SPR_UNLIKELY(ctx->irq_saved || (ctx->int_enable && (spu_ev_get(ctx) & ctx->event_mask)))) {
        CN_SPILL_KEEP(); CN_SPILL_WAIT();
        ctx->pc = 0x5028; g_spu_trampoline_fn = spu_indirect_branch; return SPR_TRAMP; }
    if (SPR_UNLIKELY(cn_stop & CN_STOP_CHUNK)) { CN_SPILL_KEEP(); CN_SPILL_WAIT(); return CN_STOP; }
    /* the entry at 0x5028 again: as the wrapper tests it */
    if (SPR_UNLIKELY(!jobmod_50f371dc382d_e3d90_region_05028_merged_ok(ctx))) {
        CN_SPILL_KEEP(); CN_SPILL_WAIT();
        return jobmod_50f371dc382d_e3d90_region_05028_lifted(ctx, ls, csr); }
    goto L_05028;

//@block 05010 core succ=05028
    goto L_05028;       /* not reached: 0x5008 above does this block's work */
