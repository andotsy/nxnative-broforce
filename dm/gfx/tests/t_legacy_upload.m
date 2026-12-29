// Adapted from seedds/nxnative 9164462, using the legacy Metal test harness.
#define main legacy_pipeline_main
#include "t_legacy_pipeline.m"
#undef main
#include <assert.h>

static uint8_t commands[65536] __attribute__((aligned(8)));
static size_t used;
static void record(uint32_t op, const void *data, size_t n) {
    op_hdr header = {op, (uint32_t)((8 + n + 7) & ~(size_t)7)};
    assert(used + header.size <= sizeof commands);
    memcpy(commands + used, &header, 8);
    if (n) memcpy(commands + used + 8, data, n);
    used += header.size;
}
static void copy(uint64_t src, uint64_t dst, uint64_t n) {
    record(OP_COPY_B2B, (uint64_t[]){src, dst, n}, 24);
}

// Paced classic presents (DM_PRESENT_MINDUR=2): the arithmetic alone, without a display.
static void slot_checks(void) {
    const double T = 1.0 / 60, A = 0.001, C = 0.0017; double e, w;
    slot_state s = {.after = A, .cut = C};
    assert(pace_gate(&s, 5.0, T, &e) == 0 && e == 0 && s.fallback == 1);          // no present shown yet: no grid, issue at once
    slot_shown(&s, 10.0, 0, T); assert(s.anchor == 10.0 && s.T == T);
    assert(pace_gate(&s, 10.0013, T, &e) == 0 && fabs(e - (10.0 + T)) < 1e-9);      // finished just after a refresh, inside the window: issued at once, for the next refresh
    w = pace_gate(&s, 10.009, T, &e);                                               // the next one waits for that refresh and is shown at the one after
    assert(fabs(w - (10.0 + T + A)) < 1e-9 && fabs(e - (10.0 + 2 * T)) < 1e-9);
    slot_state z = {.after = A, .cut = C}; slot_shown(&z, 10.0, 0, T);                // finished right at a refresh: held until the window opens, for the next refresh
    w = pace_gate(&z, 10.0002, T, &e); assert(fabs(w - (10.0 + A)) < 1e-9 && fabs(e - (10.0 + T)) < 1e-9);
    slot_state b = {.after = A, .cut = C}; slot_shown(&b, 10.0, 0, T);                          // finished after the cut, nothing ahead of it: waits for the next refresh all the same
    w = pace_gate(&b, 10.005, T, &e); assert(fabs(w - (10.0 + T + A)) < 1e-9 && fabs(e - (10.0 + 2 * T)) < 1e-9);
    double before = b.last; b.last = 0;                                             // its wake comes in time: issued, for the same refresh
    assert(pace_gate(&b, 10.0 + T + 0.00101, T, &e) == 0 && fabs(e - before) < 1e-9);
    b.last = 0; w = pace_gate(&b, 10.0 + T + 0.004, T, &e);                          // its wake comes after the cut: it takes the next refresh
    assert(fabs(w - (10.0 + 2 * T + A)) < 1e-9 && fabs(e - (10.0 + 3 * T)) < 1e-9);
    slot_state c = {.after = A, .cut = C}; slot_shown(&c, 10.0, 0, T);                          // frames about a refresh apart, never exactly: consecutive refreshes
    double now[] = {10.005, 10.0215, 10.0390, 10.0545, 10.0725}, prev = 0;
    for (int i = 0; i < 5; i++) { w = pace_gate(&c, now[i], T, &e); assert(w > now[i] && fabs(w - (e - T + A)) < 1e-9); if (i) assert(fabs(e - prev - T) < 1e-9); prev = e; }
    w = pace_gate(&c, 10.205, T, &e); assert(fabs(e - (10.0 + 14 * T)) < 1e-9);     // a late one takes the first refresh it can
    w = pace_gate(&c, 10.206, T, &e); assert(fabs(e - (10.0 + 15 * T)) < 1e-9 && fabs(w - (e - T + A)) < 1e-9);   // and the one behind it the next
    c.last = 10.207 + 10 * T; pace_gate(&c, 10.207, T, &e); assert(e < 10.207 + 2 * T);   // a refresh further ahead than a swap chain holds is not continued
    assert(pace_gate(&c, 11.5, T, &e) == 0 && e == 0 && c.last == 0);               // nothing shown for over a second: no grid
    slot_state h = {.after = A, .cut = C}; slot_shown(&h, 20.0, 0, T);                          // a game that holds each frame for two refreshes
    assert(pace_gate(&h, 20.0013, 2 * T, &e) == 0); prev = e;
    w = pace_gate(&h, 20.021, 2 * T, &e); assert(fabs(e - prev - 2 * T) < 1e-9 && fabs(w - (e - T + A)) < 1e-9);
    slot_state r = {.after = A, .cut = C}; slot_shown(&r, 30.0, 0, T);                          // the period follows the times presents were shown at
    for (int i = 1; i <= 400; i++) slot_shown(&r, 30.0 + i * 0.0166563, 0, T);
    assert(fabs(r.T - 0.0166563) < 2e-7);
    slot_shown(&r, r.anchor + 20 * r.T, 0, T); assert(r.T == T);                     // a long gap: back to the display's own period
    slot_shown(&r, r.anchor + 1.3 * r.T, 0, T); assert(r.T == T);                    // an interval off the grid does not move it
    slot_shown(&r, 50.0, 50.0, T); slot_shown(&r, 50.0 + T, 50.0, T); slot_shown(&r, 50.0 + 2 * T, 50.0 + 3 * T, T); slot_shown(&r, -1, 50.0, T);
    assert(r.on == 1 && r.later == 1 && r.early == 1 && r.never == 1 && r.anchor == 50.0 + 2 * T);
    printf("Paced presents: one refresh for each\n");
}
int main(void) { @autoreleasepool {
    slot_checks();
    mtl_init(); record(OP_END,NULL,0); mtl_exec(commands); used = 0;
    uint8_t *mem = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    assert(mem != MAP_FAILED); mtl_pool_add(mem, 65536);
    uint64_t base = (uintptr_t)mem, vb = base + 8192, ib = base + 16384;
    float first[] = {0, 0, 0, 0.5f, 0.5f, 0.5f}, second[] = {1, 1, 1, 0, 0, 0};
    uint16_t high[] = {3, 4, 5}, low[] = {0, 1, 2};
    memcpy(mem, first, sizeof first); memcpy(mem + 64, second, sizeof second);
    memcpy(mem + 128, high, sizeof high); memcpy(mem + 192, low, sizeof low);

    NSError *err = nil;
    id<MTLLibrary> lib = [g_dev newLibraryWithSource:
        @"#include <metal_stdlib>\nusing namespace metal;\n"
         "struct In { float red [[attribute(0)]]; }; struct Out { float4 p [[position]]; float red; };\n"
         "vertex Out v(In in [[stage_in]], uint id [[vertex_id]]) { uint i=id%3; "
         "return {float4(float2((i<<1)&2, i&2)*2-1, 0, 1), in.red}; }\n"
         "fragment float4 f(Out in [[stage_in]]) { return float4(in.red,0,0,1); }" options:nil error:&err];
    assert(lib);
    NvShader *vs = [NvShader new], *fs = [NvShader new]; NvProg *pr = [NvProg new];
    vs->fn = [lib newFunctionWithName:@"v"]; fs->fn = [lib newFunctionWithName:@"f"]; fs->stage = 1;
    vs->rf.nv = 1; vs->rf.v[0].ct = NVN_CT_FLOAT; memset(vs->rf.v[0].sh, 0xff, sizeof vs->rf.v[0].sh);
    fs->rf.color_known = fs->rf.color_mask = 1;
    pr->sh[0] = vs; pr->sh[1] = fs;
    prog_t prog = {.magic = MAGIC('P','R','O','G'), .serial = 721}; prog.sd[0].data = prog.sd[1].data = 1; serial_put(prog.serial, pr);
    tex_t target = {.magic = MAGIC('T','E','X',0), .serial = 722};
    target.d = (nvn_texdesc){.target=NVN_TEXTURE_TARGET_2D, .format=NVN_FORMAT_RGBA8, .width=4, .height=2, .depth=1, .levels=1, .samples=1};
    MTLTextureDescriptor *desc = tex_desc(&target, 0); desc.storageMode = MTLStorageModeShared;
    id<MTLTexture> tex = [g_dev newTextureWithDescriptor:desc]; assert(tex);
    res_add(tex); mtl_tex_init(&target); serial_put(target.serial, tex);
    mtl_sub_begin(); state_reset();
    R.rt.n = R.has_rt = 1; R.rt.color[0] = &target; R.clear_c[0] = 1;
    state_op(OP_BIND_PROGRAM, &(p_bind_program){ .prog=&prog, .stages=3});
    state_op(OP_BIND_VATTR, &(p_bind_vattr){.n=1, .st={0x0a}});
    state_op(OP_BIND_VSTREAM, &(p_bind_vstream){.n=1, .st={{.stride=4}}});
    state_op(OP_BIND_VBUF1, &(p_bind_vbuf1){.addr=vb, .size=4096});
    p_draw_idx draw = {.prim=4, .itype=1, .count=3, .instances=1, .ibuf=ib};
    record(OP_DRAW_IDX, &draw, sizeof draw); // establish the pass and both guest bindings
    copy(base, vb, sizeof first); copy(base+128, ib, sizeof high);
    record(OP_SCISSOR, &(p_scissor){0,0,2,2}, sizeof(p_scissor));
    record(OP_DRAW_IDX, &draw, sizeof draw);
    copy(base+64, vb, sizeof second); copy(base+192, ib, sizeof low);
    record(OP_SCISSOR, &(p_scissor){2,0,2,2}, sizeof(p_scissor));
    record(OP_DRAW_IDX, &draw, sizeof draw);
    copy(vb, base+32768, sizeof second); // a dependent GPU read must see the final copy
    record(OP_END, NULL, 0);
    uint64_t before = g_stat_pass;
    mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
    uint8_t pixels[32]; [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
    assert(pixels[0] == 128 && pixels[12] == 255);
    assert(!memcmp((void *)vb, mem + 64, sizeof second) && !memcmp((void *)ib, low, sizeof low));
    assert(!memcmp(mem + 32768, mem + 64, sizeof second) && S.vbuf[0].address == vb && S.vbuf[0].size == 4096);
    printf("t_draw_upload: pixels %u/%u, render passes %llu\n", pixels[0], pixels[12], (unsigned long long)(g_stat_pass-before));
    printf("held=%u forwarded=%u fallback=%u\n",bf_counts.held,bf_counts.forwarded,bf_counts.misses);
    assert(g_stat_pass-before == (bf_fast() ? 1 : 3));
    if (bf_fast()) assert(bf_counts.forwarded == 2 && bf_counts.held == 4);

    // Draw through two queue capacities, refreshing one uniform, and
    // interleave redundant targets with texture-only invalidation barriers.
    used = 0; before = g_stat_pass;
    mtl_sub_begin();
    record(OP_SCISSOR, &(p_scissor){0,0,4,2}, sizeof(p_scissor));
    record(OP_DRAW_IDX, &draw, sizeof draw);
    p_set_rt rt = R.rt;
    struct { uint64_t dst, n; uint32_t value; } u = {base+24576, 4, 0};
    for (int i = 0; i < 36; ++i) {
        uint32_t bits = NVN_BARRIER_INVALIDATE_TEXTURE_BIT;
        record(OP_BARRIER, &bits, sizeof bits);
        record(OP_SET_RT, &rt, sizeof rt);
        copy(base+(i%2 ? 64 : 0), vb, sizeof first);
        copy(base+192, ib, sizeof low);
        u.value = 100+i;
        record(OP_UPDATE_UB, &u, 20);
        record(OP_DRAW_IDX, &draw, sizeof draw);
    }
    record(OP_END, NULL, 0);
    mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
    [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
    for (int i = 0; i < 8; ++i) assert(pixels[4*i] == 255 && pixels[4*i+1] == 0 && pixels[4*i+2] == 0 && pixels[4*i+3] == 255);
    assert(*(uint32_t *)(mem+24576)==135 && !memcmp((void *)vb,second,sizeof second));
    assert(!bf_pending && !g_nubd);
    printf("Repeated uploads: %llu passes, %u forwarded, %u same-target, %u superseded\n",
           (unsigned long long)(g_stat_pass-before),bf_counts.forwarded,bf_counts.same_rt,bf_counts.coalesced);
    if (bf_fast()) assert(g_stat_pass-before == (bf_wide_queue ? 2 : 3) && bf_counts.coalesced > 0);
    else assert(g_stat_pass-before == 37);

    // Ordering bits remain a real boundary, even alongside an invalidation.
    used = 0; before = g_stat_pass;
    mtl_sub_begin();
    record(OP_DRAW_IDX, &draw, sizeof draw);
    uint32_t order = NVN_BARRIER_ORDER_PRIMITIVES_BIT | NVN_BARRIER_INVALIDATE_TEXTURE_BIT;
    record(OP_BARRIER, &order, sizeof order);
    record(OP_DRAW_IDX, &draw, sizeof draw);
    record(OP_END, NULL, 0);
    mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
    assert(g_stat_pass-before == 2);

    // Sampling an attachment by serial or storage cannot cross the join.
    if (bf_fast()) {
        tex_t alias = target;
        alias.serial = nvn_new_serial();
        target.mem = alias.mem = mem+40960;
        target.L.size = alias.L.size = 1024;
        mtl_reg_tex(13,&alias,NULL);
        mtl_reg_tex(14,&target,NULL);
        assert(!bf_texture_ok(13) && !bf_texture_ok(14));
        assert(!bf_texture_ok(65535));
        target.mem = NULL;
        fs->rf.nb = 1;
        fs->rf.b[0] = (nvn_rbind){.kind=NVN_RB_IMG,.rw=1};
        assert(!bf_program_ok(pr,0));
        assert(bf_program_block(pr,0) == BF_shaderWrite);
        fs->rf.nb = 0;
    }

    // GPU-produced source bytes must land before a later copy feeds the vertex stage.
    used = 0; before = g_stat_pass;
    mtl_sub_begin();
    copy(base, base+4096, sizeof first);
    record(OP_DRAW_IDX, &draw, sizeof draw);
    copy(base+4096, vb, sizeof first);
    record(OP_DRAW_IDX, &draw, sizeof draw);
    record(OP_END, NULL, 0); mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
    [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
    assert(g_stat_pass - before == 2 && pixels[12] == 0 && !memcmp((void *)vb, mem, sizeof first));

    // The older bytes outside a partial overwrite still participate in the draw.
    // An inline update of its source follows the copy in guest order.
    used = 0; before = g_stat_pass;
    mtl_sub_begin();
    record(OP_DRAW_IDX, &draw, sizeof draw);
    copy(base+64, vb, sizeof second);
    copy(base, vb, sizeof(float));
    record(OP_DRAW_IDX, &draw, sizeof draw);
    struct { uint64_t dst, n; float value; } update = {base, sizeof(float), 0.25f};
    copy(base, ib, sizeof(float));
    record(OP_UPDATE_UB, &update, 2*sizeof(uint64_t) + sizeof(float));
    record(OP_END, NULL, 0); mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
    assert(g_stat_pass - before == 2 && *(float *)vb == 0 && ((float *)vb)[1] == 1);
    assert(*(float *)ib == 0 && *(float *)mem == 0.25f);
    if (bf_trace_uploads) {
        assert(bf_rejected[BF_noEncoder].count);
        assert(bf_rejected[bf_write_ranges ? BF_srcPending : BF_pageWritten].count);
        mtl_set_frame(300);
        bf_report();
        assert(!bf_probe_count && !bf_counts.copies);
        for (int i=1; i<BF_reason_count; i++) assert(!bf_rejected[i].count);
    }
    // The earlier inline write marked the first page GPU-written. Keep
    // that hazard test, and put the CPU-only upload ring on a fresh page.
    uint64_t cpu=base+28672;
    memcpy((void *)(cpu+64),second,sizeof second);
    memcpy((void *)(cpu+128),high,sizeof high);
    memcpy((void *)(cpu+192),low,sizeof low);
    if (bf_fast() && (!bf_write_ranges || bf_trace_uploads))
        assert(bf_pages(base+64,sizeof second,0) && !bf_pages(cpu+64,sizeof second,0));
    // With the new tracker, exercise a page touched by a previous GPU
    // update. This is the exact case where the old page test rejected it.
    if (bf_write_ranges) cpu=base;
    // Copy, then bind, then draw. The source is white and the initial
    // destination is black. Verify the pixels as well as the final copy.
    const uint64_t later = base+49152;
    draw.ibuf = cpu+192;
    unsigned forwarded = bf_counts.forwarded;
    used = 0; before = g_stat_pass; mtl_sub_begin();
    record(OP_DRAW_IDX, &draw, sizeof draw);
    copy(cpu+64, later, sizeof second);
    record(OP_BIND_VBUF1, &(p_bind_vbuf1){.addr=later, .size=4096}, sizeof(p_bind_vbuf1));
    record(OP_DRAW_IDX, &draw, sizeof draw);
    record(OP_END, NULL, 0); mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
    [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
    for (int i=0; i<8; i++) assert(pixels[i*4]==255 && pixels[i*4+3]==255);
    assert(!memcmp((void *)later,mem+64,sizeof second));
    assert(S.vbuf[0].address==later && S.vbuf[0].size==4096 && !bf_pending && !bf_unresolved);
    printf("Late vertex: %llu passes, %u forwarded, pixel=%u\n",
           (unsigned long long)(g_stat_pass-before), bf_counts.forwarded-forwarded,pixels[0]);
    if (bf_defer_geometry) {
        assert(g_stat_pass-before==1 && bf_counts.forwarded==forwarded+1);
        assert(bf_counts.late_draws==1 && bf_counts.same_pass==1 && bf_counts.late_vertex==1);
        if (bf_write_ranges && bf_trace_uploads)
            assert(bf_wr.rescued==1 && bf_wr.scans==1 && !bf_wr.scan_current && !bf_wr.scan_prior);
    } else {
        assert(g_stat_pass-before==2 && bf_counts.forwarded==forwarded);
        if (bf_trace_uploads) {
            assert(bf_rejected[BF_unbound].count==1);
            assert(bf_rejected[BF_unbound].now.other==1 && bf_rejected[BF_unbound].next.vertex==1);
        }
    }
    if (bf_trace_uploads) {
        used=0; mtl_sub_begin();
        record(OP_DRAW_IDX,&draw,sizeof draw);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(!bf_probe_count && bf_can_join());
        // Only call the predicate for malformed shapes, never submit them.
        assert(!bf_try_upload(cpu, later, 0));
        assert(!bf_try_upload(cpu, later, 65537));
        assert(!bf_try_upload(cpu+1, later, 4));
        assert(!bf_try_upload(cpu, later+1, 4));
        assert(!bf_try_upload(later, later+4, 8));
        assert(bf_rejected[BF_empty].count==1 && bf_rejected[BF_large].count==1);
        assert(bf_rejected[BF_unalignedSrc].count==1 && bf_rejected[BF_unalignedDst].count==1);
        assert(bf_rejected[BF_overlap].count==1);
        for (int i=0; i<30; ++i) assert(!bf_try_upload(cpu, later, 0));
        assert(bf_rejected[BF_empty].overflow==3);
        assert(mtl_wait(mtl_sub_commit(), 5000000000ull) && !mtl_last_commit_error());
        assert(!memcmp((void *)later,mem+64,sizeof second));
        mtl_set_frame(600);
        bf_report();
        assert(!bf_probe_count && !bf_counts.copies);
    }
    // Rebind both buffers on each sprite, with the index range in the
    // unused tail of the nominal vertex binding. Alternate white and black.
    used=0; before=g_stat_pass; forwarded=bf_counts.forwarded;
    mtl_sub_begin();
    record(OP_DRAW_IDX,&draw,sizeof draw);
    for (int i=0; i<12; i++) {
        uint64_t stream = base+36864+256*i;
        draw.ibuf=stream+64;
        copy(cpu+64,stream,sizeof second);
        copy(cpu+(i%2 ? 128 : 192),draw.ibuf,sizeof low);
        record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=stream,.size=4096},sizeof(p_bind_vbuf1));
        record(OP_DRAW_IDX,&draw,sizeof draw);
    }
    record(OP_END,NULL,0); mtl_exec(commands);
    assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
    [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
    assert(pixels[0]==0 && pixels[12]==0 && pixels[3]==255);
    for (int i=0; i<12; ++i) {
        const uint8_t *ptr=mem+36864+256*i;
        assert(!memcmp(ptr,second,sizeof second) && !memcmp(ptr+64,i%2?high:low,sizeof low));
    }
    assert(!bf_unresolved && !bf_pending && S.vbuf[0].address==base+36864+256*11);
    printf("Late pairs: %llu passes, %u forwarded, pixel=%u\n",
           (unsigned long long)(g_stat_pass-before),bf_counts.forwarded-forwarded,pixels[0]);
    assert(g_stat_pass-before==(bf_defer_geometry ? 1 : 13));
    if (bf_defer_geometry) {
        assert(bf_counts.forwarded-forwarded==12 && bf_counts.late_index==12);
        // First three indices read a float we did not upload. The older
        // destination values must survive the short copy.
        uint64_t partial=base+57344;
        memcpy((void *)partial,second,sizeof second);
        draw.ibuf=cpu+192;
        used=0; before=g_stat_pass; forwarded=bf_counts.forwarded; mtl_sub_begin();
        record(OP_DRAW_IDX,&draw,sizeof draw);
        copy(cpu+64,partial,sizeof(float));
        record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=partial,.size=4096},sizeof(p_bind_vbuf1));
        record(OP_DRAW_IDX,&draw,sizeof draw);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
        assert(g_stat_pass-before==2 && bf_counts.forwarded==forwarded && !bf_unresolved);
        assert(pixels[0]==255 && pixels[12]==255);
        if (bf_trace_uploads) assert(bf_fallbacks[BF_vertexRange]==1);
        // A copy never bound by the next draw lands before it instead.
        used=0; before=g_stat_pass; mtl_sub_begin();
        record(OP_DRAW_IDX,&draw,sizeof draw);
        copy(cpu+64,base+53248,sizeof second);
        record(OP_DRAW_IDX,&draw,sizeof draw);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(!memcmp(mem+53248,second,sizeof second) && g_stat_pass-before==2);
        assert(!bf_pending && !bf_unresolved && !bf_watch && bf_counts.forwarded==forwarded);
        if (bf_trace_uploads) {
            assert(bf_fallbacks[BF_notGeometry]==1);
            mtl_set_frame(900); bf_report();
        }

        // A real ordering barrier between upload and bind must be honored.
        // Fill every queue bit in another pass, then force an ordered drain.
        unsigned flushed=bf_counts.late_flushed, bounds=bf_counts.boundary;
        used=0; before=g_stat_pass; mtl_sub_begin();
        record(OP_DRAW_IDX,&draw,sizeof draw);
        copy(cpu+64,base+61440,sizeof second);
        record(OP_BARRIER,&order,sizeof order);
        record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=base+61440,.size=4096},sizeof(p_bind_vbuf1));
        record(OP_DRAW_IDX,&draw,sizeof draw);
        for (unsigned i=0; i<=bf_queue_limit(); i++) copy(cpu+64,base+45056+i*32,sizeof second);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(g_stat_pass-before==2 && !bf_pending && !bf_unresolved);
        assert(bf_counts.boundary==bounds+1 && bf_counts.late_flushed==flushed+bf_queue_limit()+1);
        assert(!memcmp(mem+61440,second,sizeof second));
        for (unsigned i=0; i<=bf_queue_limit(); i++) assert(!memcmp(mem+45056+i*32,second,sizeof second));

        // No forward should be reported if scissoring discards the draw.
        unsigned skipped=bf_counts.skipped;
        used=0; forwarded=bf_counts.forwarded; mtl_sub_begin();
        record(OP_DRAW_IDX,&draw,sizeof draw);
        copy(cpu+64,base+53248,sizeof second);
        record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=base+53248,.size=4096},sizeof(p_bind_vbuf1));
        record(OP_SCISSOR,&(p_scissor){8,0,4,2},sizeof(p_scissor));
        record(OP_DRAW_IDX,&draw,sizeof draw);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(!bf_watch && !bf_pending && !bf_unresolved && bf_counts.forwarded==forwarded);
        assert(bf_counts.skipped==skipped+1);
        if (bf_trace_uploads) { mtl_set_frame(1200); bf_report(); }
    }
    if (bf_write_ranges) {
        // Write a few bytes on the same page as CPU-authored data. Adjacent
        // bytes, even after the legacy 256-entry list fills, are independent.
        mtl_sub_begin();
        for (unsigned i=0; i<300; ++i) mtl_sub_copy(cpu+64,base+2048+4*i,4);
        assert(g_pend_over && bf_source_block(base+2048,4,1)==BF_srcPending);
        assert(bf_source_block(base+2044,4,1)==BF_ok);
        assert(bf_source_block(base+2045,4,1)==BF_srcPending);
        assert(bf_source_block(base+3248,4,1)==BF_ok);
        assert(bf_source_block(base+3247,4,1)==BF_srcPending);
        uint64_t fence=mtl_sub_commit();
        assert(mtl_wait(fence,5000000000ull) && !mtl_last_commit_error());
        mtl_sub_begin();
        assert(bf_source_block(base+2048,1200,1)==BF_ok);
        // The pending write to an adjacent portion of the upload page
        // must not block either the vertex or index reads in this draw.
        mtl_sub_copy(cpu+64,base+2048,4);
        used=0; before=g_stat_pass; forwarded=bf_counts.forwarded;
        record(OP_SCISSOR,&(p_scissor){0,0,4,2},sizeof(p_scissor));
        record(OP_DRAW_IDX,&draw,sizeof draw);
        copy(base+2048,base+61440,4);
        record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=base+61440,.size=4096},sizeof(p_bind_vbuf1));
        record(OP_DRAW_IDX,&draw,sizeof draw);
        copy(cpu+64,base+49152,sizeof second);
        record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=base+49152,.size=4096},sizeof(p_bind_vbuf1));
        record(OP_DRAW_IDX,&draw,sizeof draw);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(g_stat_pass-before==2 && bf_counts.forwarded==forwarded+1);
        assert(!memcmp(mem+61440,second,4) && !memcmp(mem+49152,second,sizeof second));
        [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
        assert(pixels[0]==255 && pixels[12]==255 && !bf_unresolved && !bf_pending);
        if (bf_trace_uploads) { mtl_set_frame(1500); bf_report(); }
        printf("Live write check: rejected overlap, forwarded disjoint upload, pixel=%u\n",pixels[0]);
        // Reproduce the captured command order. Only cache invalidations
        // can leave pending pairs in this pass. Never mask off ordering bits.
        const uint32_t shader = NVN_BARRIER_INVALIDATE_SHADER_BIT;
        const uint32_t texture = NVN_BARRIER_INVALIDATE_TEXTURE_BIT;
        uint32_t masks[] = {shader, shader|texture, texture, shader|1, shader|2,
                            shader|4, shader|8, shader|0x40, shader|0x80, shader|0x100};
        for (unsigned b=0; b<sizeof masks/sizeof masks[0]; b++) {
            uint32_t bits=masks[b];
            // Match both upload bits at the far end of the extended queue.
            unsigned pairs=bf_wide_queue ? 32 : 12;
            unsigned expect=(bits==texture || (bf_shader_barrier && b<2)) ? pairs : 0;
            unsigned matched=bf_counts.bar_draws, held=bf_counts.bar_kept;
            unsigned late=bf_counts.late_flushed;
            used=0; before=g_stat_pass; forwarded=bf_counts.forwarded;
            mtl_sub_begin();
            record(OP_DRAW_IDX,&draw,sizeof draw);
            for (unsigned j=0; j<pairs; j++) {
                uint64_t stream = base+36864+256*j;
                draw.ibuf=stream+64;
                memset((void *)stream,0,80);
                copy(cpu+64,stream,sizeof second);
                copy(cpu+(j%2 ? 128 : 192),draw.ibuf,sizeof low);
                record(OP_BARRIER,&bits,sizeof bits);
                record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=stream,.size=sizeof second},sizeof(p_bind_vbuf1));
                record(OP_DRAW_IDX,&draw,sizeof draw);
            }
            record(OP_END,NULL,0); mtl_exec(commands);
            assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
            assert(bf_counts.forwarded-forwarded==expect && g_stat_pass-before==pairs+1-expect);
            assert(bf_counts.bar_draws-matched==(b<2 ? expect : 0));
            assert(bf_counts.bar_kept-held==bf_counts.bar_draws-matched);
            assert(bf_counts.late_flushed-late==2*(pairs-expect));
            assert(!bf_carried && !bf_pending && !bf_unresolved);
            [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
            for (int j=0; j<8; j++) assert(pixels[j*4]==0 && pixels[j*4+3]==255);
            for (int j=0; j<pairs; j++) {
                const uint8_t *p=mem+36864+256*j;
                assert(!memcmp(p,second,sizeof second) && !memcmp(p+64,j%2?high:low,sizeof low));
            }
            printf("Barrier %#x: %llu passes, %u forwarded\n",bits,
                   (unsigned long long)(g_stat_pass-before),bf_counts.forwarded-forwarded);
        }
        if (bf_shader_barrier) {
            // Admission is provisional. Neither an unbound upload nor a
            // subsequent ordering command may reach a redirected draw.
            for (int ordered=0; ordered<=1; ordered++) {
                unsigned old=bf_counts.bar_flushed;
                used=0; before=g_stat_pass; forwarded=bf_counts.forwarded;
                mtl_sub_begin();
                record(OP_DRAW_IDX,&draw,sizeof draw);
                copy(cpu+64,base+53248,sizeof second);
                record(OP_BARRIER,&shader,sizeof shader);
                if (ordered) record(OP_BARRIER,&order,sizeof order);
                record(OP_DRAW_IDX,&draw,sizeof draw);
                record(OP_END,NULL,0); mtl_exec(commands);
                assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
                assert(bf_counts.bar_flushed==old+1 && bf_counts.forwarded==forwarded);
                assert(g_stat_pass-before==2 && !bf_carried && !bf_pending && !bf_unresolved);
                assert(!memcmp(mem+53248,second,sizeof second));
            }
        }
        if (bf_trace_uploads) { mtl_set_frame(1800); bf_report(); }
        // Six 16-bit indices occupy 12 bytes. The update begins at +16,
        // outside the actual read but inside the conservative 24-byte span.
        if (bf_shader_barrier) {
            const uint64_t source = base+24576, stream = base+54016, index = base+54528;
            uint16_t triangles[6]={0,1,2,0,1,2};
            memcpy((void *)source,triangles,sizeof triangles);
            struct { uint64_t dst, size; uint8_t data[144]; } u = {source+16,144,{0}};
            memset(u.data,0x5a,sizeof u.data);
            used=0; before=g_stat_pass; forwarded=bf_counts.forwarded;
            mtl_sub_begin();
            record(OP_DRAW_IDX,&draw,sizeof draw);
            copy(cpu+64,stream,sizeof second);
            copy(source,index,sizeof triangles);
            record(OP_BARRIER,&shader,sizeof shader);
            record(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=stream,.size=sizeof second},sizeof(p_bind_vbuf1));
            record(OP_UPDATE_UB,&u,sizeof u);
            draw.ibuf=index; draw.count=6;
            record(OP_DRAW_IDX,&draw,sizeof draw);
            record(OP_END,NULL,0); mtl_exec(commands);
            assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
            assert(g_stat_pass-before==(bf_index_bytes ? 1 : 2));
            assert(bf_counts.forwarded==forwarded+1);
            assert(!memcmp((void *)index,triangles,sizeof triangles));
            assert(!memcmp((void *)(source+16),u.data,sizeof u.data));
            [tex getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
            for (int j=0; j<8; j++) assert(pixels[j*4]==255 && pixels[j*4+3]==255);
            printf("Six indices, update at +16: %llu passes, pixel=%u\n",
                (unsigned long long)(g_stat_pass-before),pixels[0]);
            // Check byte boundaries and the unchanged 32-bit/indirect fallback.
            assert(!g_nubd);
            p_draw_idx probe=draw;
            probe.ibuf=source;
            g_nubd=1;
            for (int off=0; off<=24; off++) {
                g_ubd[0].lo=source+off; g_ubd[0].hi=source+off+4;
                probe.itype=1;
                assert(ubd_conflict(pr,NULL,&probe)==(off<(bf_index_bytes?12:24)));
                probe.itype=2;
                assert(ubd_conflict(pr,NULL,&probe)==(off<24));
                probe.itype=1; probe.ind=base+40960;
                assert(ubd_conflict(pr,NULL,&probe)==(off<24));
                probe.ind=0;
            }
            g_nubd=0; g_ubd[0]=(ubd_ent){0};
            // Pure invalidation can share a blit only for disjoint writes.
            // Check read-after-write visibility at the next encoder as well.
            for (int test=0; test<7; test++) {
                uint32_t bits = test==3 ? shader|1 : test==4 ? 0x40 : test==5 ? texture : shader;
                unsigned expect=bf_batch_updates && (test==0 || test==5 || test==6);
                uint64_t input=base+4096, output=base+6144, result=base+12288;
                uint8_t original[32]; memset(original,0x35,sizeof original);
                memcpy((void *)input,original,sizeof original);
                memset((void *)output,0,sizeof original);
                u.dst=test==1?input+16:test==2?output+16:output+32;
                uint64_t waits=g_pass_order_waits;
                used=0; mtl_sub_begin();
                copy(input,output,sizeof original);
                record(OP_BARRIER,&bits,sizeof bits);
                if (test==6) record(OP_BARRIER,&texture,sizeof texture);
                record(OP_UPDATE_UB,&u,sizeof u);
                if (test==6) copy(u.dst,result,144);
                record(OP_END,NULL,0); mtl_exec(commands);
                assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
                if (test==6) assert(!memcmp((void *)result,u.data,sizeof u.data));
                assert(!memcmp((void *)output,original,test==2?16:sizeof original));
                assert(!memcmp((void *)u.dst,u.data,sizeof u.data));
                assert(!bf_blit_hold && !g_blit);
                printf("Blit case %d: %llu encoder waits, merged=%u\n",test,
                    (unsigned long long)(g_pass_order_waits-waits),expect);
                // The follow-up copy lands after the postponed boundary. With batched copies (DM_NVN_COPY_BATCH) the copy
                // and the update share one compute encoder unless one touches what the other reads or writes: the update
                // into the copy's source (1) or destination (2), and the copy that reads the update back (6), close the batch.
                if (g_copy_batch>0) assert(g_pass_order_waits-waits==((test==1 || test==2 || test==6) ? 2 : 1));
                else assert(g_pass_order_waits-waits==((expect && test!=6) ? 1 : 2));
            }
            if (bf_trace_uploads) {
                int held_blits=bf_batch_updates && g_copy_batch<=0;   // batched copies open no blit encoder to hold
                assert(bf_inline_stats.joined==(held_blits?3:0));
                assert(bf_inline_stats.hazards==(held_blits?2:0));
                mtl_set_frame(2100); bf_report();
            }
        }
    }
    // Replay a fullscreen scene and a narrow clip at the far right. Real Metal
    // draws and reads exercise both the physical image and guest coordinates.
    if (getenv("DM_BROFORCE_HALF_SCENE")) {
        int half = bf_fast() && !strcmp(getenv("DM_BROFORCE_HALF_SCENE"),"1");
        assert(bf_half_scene == half);
        // The game's picture: 1280x720, or DM_TEST_BF_PICTURE (the renderer's dm_broforce_picture without a host) where the Broforce path is on
        const int W=(int)bf_guest_w, H=(int)bf_guest_h; unsigned tw=0, th=0;
        if (bf_fast() && dm_broforce_picture(&tw,&th)) assert(W==(int)tw && H==(int)th); else assert(W==1280 && H==720);
        tex_t color = {.magic=MAGIC('T','E','X',0),.serial=931};
        color.d=(nvn_texdesc){.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8,
            .flags=NVN_TEXTURE_FLAGS_COMPRESSIBLE,.width=W,.height=H,.depth=1,.levels=1,.samples=1};
        tex_t z=color; z.serial=932; z.d.format=NVN_FORMAT_DEPTH24_STENCIL8;
        tex_t out=color; out.serial=933; out.off=0x500000;
        mtl_tex_init(&color); mtl_tex_init(&z); mtl_tex_init(&out);
        memcpy((void *)vb,second,sizeof second); memcpy((void *)ib,low,sizeof low);
        mtl_sub_begin(); state_reset(); used=0;
        R.rt=(p_set_rt){.n=1,.color={&color},.depth=&z}; R.has_rt=1;
        R.clear_c[0]=R.clear_d=R.clear_s=1; R.cd=.25; R.cs=37; R.cc[0]=MTLClearColorMake(0,0,1,1);
        state_op(OP_BIND_PROGRAM,&(p_bind_program){.prog=&prog,.stages=3});
        state_op(OP_BIND_VATTR,&(p_bind_vattr){.n=1,.st={0x0a}});
        state_op(OP_BIND_VSTREAM,&(p_bind_vstream){.n=1,.st={{.stride=4}}});
        state_op(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=vb,.size=4096});
        p_viewports vp={.n=1,.v={{0,0,W,H,0,1}}};
        record(OP_VIEWPORTS,&vp,sizeof vp);
        record(OP_SCISSOR,&(p_scissor){W*3/4,H*3/4,W/4,H/4},sizeof(p_scissor));
        p_draw_idx tri={.prim=4,.itype=1,.count=3,.instances=1,.ibuf=ib};
        record(OP_DRAW_IDX,&tri,sizeof tri);
        record(OP_SCISSOR,&(p_scissor){0,0,128,32},sizeof(p_scissor));
        record(OP_CLEAR_COLOR,&(p_clear_color){.mask=15,.rgba={0,1,0,1}},sizeof(p_clear_color));
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        id<MTLTexture> surface=tex_mtl(&color), depth=tex_mtl(&z);
        const char *sh=getenv("DM_BROFORCE_SCENE_HEIGHT");   // 360 unless set; the checks below hold for any size whose edges fall on 4 guest pixels
        assert(bf_scene_h==(unsigned)(half&&sh?atoi(sh):360) && bf_scene_w==bf_scene_h*bf_guest_w/bf_guest_h);
        assert(surface.width==(half?bf_scene_w:(unsigned)W) && surface.height==(half?bf_scene_h:(unsigned)H));
        // The depth-stencil texture keeps its full size, or takes the scene's under DM_BROFORCE_SCENE_TARGETS=all
        assert(depth.width==(half&&bf_scene_all?bf_scene_w:(unsigned)W) && depth.height==(half&&bf_scene_all?bf_scene_h:(unsigned)H));
        assert(depth.pixelFormat==MTLPixelFormatDepth32Float_Stencil8);
        assert(bf_scaled(&color,surface)==half);
        uint8_t px[64];
        NVNcopyRegion region={.xoffset=W*3/4-1,.yoffset=H*3/4-1,.width=3,.height=3,.depth=1};
        memset(px,0xcc,sizeof px); mtl_read_texels(&color,0,0,&region,px,16,48);
        assert(px[2]==255 && px[0]==0 && px[12]==0xcc && px[18]==255 && px[20]==255 && px[22]==0);
        region=(NVNcopyRegion){.width=2,.height=2,.depth=1};
        mtl_read_texels(&color,0,0,&region,px,8,16); assert(px[1]==255 && !px[0] && !px[2]);
        id<MTLBuffer> ds=[g_dev newBufferWithLength:512 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb=q_cb();
        id<MTLBlitCommandEncoder> bl=[cb blitCommandEncoder];
        for (int plane=0;plane<2;plane++)
            [bl copyFromTexture:depth sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                sourceSize:MTLSizeMake(1,1,1) toBuffer:ds destinationOffset:plane*256
                destinationBytesPerRow:256 destinationBytesPerImage:256
                options:plane?MTLBlitOptionStencilFromDepthStencil:MTLBlitOptionDepthFromDepthStencil];
        [bl endEncoding]; [cb commit]; [cb waitUntilCompleted];
        assert(!cb.error && *(float *)ds.contents==.25f && ((uint8_t *)ds.contents)[256]==37);
        region=(NVNcopyRegion){.xoffset=W-4,.yoffset=H-4,.width=4,.height=4,.depth=1};
        // A buffer upload to a corner, followed by texture and buffer copies.
        mtl_sub_begin(); used=0;
        memset(mem+40960,0x7a,64); memset(mem+41152,0,64);
        p_copy_b2t upload={.tex=&color,.r=region,.src=base+40960};
        p_copy_t2t transfer={.src=&color,.dst=&out,.sr=region,.dr=region};
        p_copy_b2t read={.tex=&color,.r=region,.src=base+41152};
        record(OP_COPY_B2T,&upload,sizeof upload);
        record(OP_COPY_T2T,&transfer,sizeof transfer);
        record(OP_COPY_T2B,&read,sizeof read);
        record(OP_END,NULL,0); mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(!memcmp(mem+40960,mem+41152,64));
        assert(tex_mtl(&out).width==(unsigned)W); // first used as a copy destination
        mtl_read_texels(&out,0,0,&region,px,16,64); assert(!memcmp(px,mem+40960,64));
        region=(NVNcopyRegion){.xoffset=W-10,.yoffset=H-10,.width=2,.height=2,.depth=1};
        mtl_read_texels(&color,0,0,&region,px,8,16); assert(px[0]==255 && !px[2]);
        MTLScissorRect thin=bf_half_scissor((MTLScissorRect){W-1,H-1,1,1});
        assert(thin.x==bf_scene_w-1 && thin.y==bf_scene_h-1 && thin.width==1 && thin.height==1);
        tex_t other=color;
        other.d.width=W/2; other.d.height=H/2;
        assert(!bf_scene_candidate(&other,tex_desc(&other,0)));
        other=color; other.d.flags|=NVN_TEXTURE_FLAGS_IMAGE;
        assert(!bf_scene_candidate(&other,tex_desc(&other,0)));
        other=color; other.d.levels=2; assert(!bf_scene_candidate(&other,tex_desc(&other,0)));
        other=color; other.has_layout=1; assert(!bf_scene_candidate(&other,tex_desc(&other,0)));
        if (half && bf_trace_uploads) {
            assert(bf_scene.passes && bf_scene.depth && bf_scene.draws && bf_scene.transfers==3);
            mtl_set_frame(2400); bf_report();
        }
        printf("Scene %lux%lu: scissor, color, depth and all copies passed\n",
            (unsigned long)surface.width,(unsigned long)surface.height);
        // The scene's depth-stencil texture cleared in a pass of its own, with no color target, as the game
        // does twice a frame: the clear lands whichever size the texture has, and a second one restores it.
        for (int step=1;step<3;step++) {
            mtl_sub_begin(); state_reset(); used=0;
            R.rt=(p_set_rt){.n=0,.depth=&z}; R.has_rt=1; R.clear_d=R.clear_s=1;
            R.cd=step==1?.75:.25; R.cs=step==1?9:37;
            rp_flush();
            record(OP_END,NULL,0); mtl_exec(commands);
            assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
            cb=q_cb(); bl=[cb blitCommandEncoder];
            for (int plane=0;plane<2;plane++)
                [bl copyFromTexture:depth sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(10,10,0)
                    sourceSize:MTLSizeMake(1,1,1) toBuffer:ds destinationOffset:plane*256
                    destinationBytesPerRow:256 destinationBytesPerImage:256
                    options:plane?MTLBlitOptionStencilFromDepthStencil:MTLBlitOptionDepthFromDepthStencil];
            [bl endEncoding]; [cb commit]; [cb waitUntilCompleted];
            assert(!cb.error && *(float *)ds.contents==(step==1?.75f:.25f) && ((uint8_t *)ds.contents)[256]==(step==1?9:37));
        }
        printf("Scene depth %lux%lu cleared in a pass of its own\n",(unsigned long)depth.width,(unsigned long)depth.height);
        // A full clear must cover the backing store. The middle draw uses
        // only the visible crop, then the last one goes outside it. A picture
        // as large as the window texture (console mode at 16:9) has no crop.
        if (W<1600) {
        tex_t window=color; window.serial=934; window.off=0x1000000;
        window.d.width=1920; window.d.height=1080; window.d.flags=NVN_TEXTURE_FLAGS_DISPLAY;
        tex_t wz=z; wz.serial=935; wz.off=0x2000000; wz.d.width=1920; wz.d.height=1080;
        mtl_tex_init(&window); mtl_tex_init(&wz); mtl_xv_window_tex(window.serial);
        mtl_sub_begin(); state_reset(); used=0;
        p_set_rt win={.n=1,.color={&window},.depth=&wz};
        R.rt=win; R.has_rt=1; R.clear_c[0]=R.clear_d=R.clear_s=1;
        R.cc[0]=MTLClearColorMake(0,0,1,1); R.cd=1; R.cs=19;
        rp_flush();
        state_op(OP_BIND_PROGRAM,&(p_bind_program){.prog=&prog,.stages=3});
        state_op(OP_BIND_VATTR,&(p_bind_vattr){.n=1,.st={0x0a}});
        state_op(OP_BIND_VSTREAM,&(p_bind_vstream){.n=1,.st={{.stride=4}}});
        state_op(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=vb,.size=4096});
        vp.v[0][2]=1920; vp.v[0][3]=1080;
        record(OP_VIEWPORTS,&vp,sizeof vp);
        record(OP_SCISSOR,&(p_scissor){0,0,W,H},sizeof(p_scissor));
        record(OP_DRAW_IDX,&tri,sizeof tri);
        record(OP_SET_RT,&win,sizeof win);
        record(OP_CLEAR_DS,&(p_clear_ds){.depth=.5,.depth_mask=1,.stencil=3,.stencil_mask=255},sizeof(p_clear_ds));
        record(OP_DRAW_IDX,&tri,sizeof tri);
        record(OP_SCISSOR,&(p_scissor){1600,900,64,64},sizeof(p_scissor));
        record(OP_DRAW_IDX,&tri,sizeof tri);
        record(OP_END,NULL,0);
        before=g_stat_pass; mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(!bf_window_pass && !g_enc && g_stat_pass-before==2);
        if (bf_trace_uploads && bf_pass_reuse) {
            assert(bf_pass_stats.window_passes==1 && bf_pass_stats.window_splits==1);
            assert(bf_pass_stats.window_clears==1);
        }
        if (bf_pass_reuse) {
            // Read across the scissor edge in both planes. Only the first
            // sample should have been touched by the in-pass clear.
            cb=q_cb(); bl=[cb blitCommandEncoder];
            for (int plane=0;plane<2;plane++)
                [bl copyFromTexture:tex_mtl(&wz) sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(W-1,H-1,0)
                    sourceSize:MTLSizeMake(2,1,1) toBuffer:ds destinationOffset:plane*256
                    destinationBytesPerRow:256 destinationBytesPerImage:256
                    options:plane?MTLBlitOptionStencilFromDepthStencil:MTLBlitOptionDepthFromDepthStencil];
            [bl endEncoding]; [cb commit]; [cb waitUntilCompleted];
            assert(!cb.error && ((float *)ds.contents)[0]==.5f && ((float *)ds.contents)[1]==1.f);
            assert(((uint8_t *)ds.contents)[256]==3 && ((uint8_t *)ds.contents)[257]==19);
        }
        int below=H<1080;   // a 1080-line picture ends at the window texture's last row
        region=(NVNcopyRegion){.xoffset=W-1,.yoffset=H-1,.width=2,.height=1+below,.depth=1};
        mtl_read_texels(&window,0,0,&region,px,8,8+8*below);
        assert(px[0]==255 && !px[2] && px[6]==255 && (!below || (px[10]==255 && px[14]==255)));
        region.xoffset=1600; region.yoffset=900;
        mtl_read_texels(&window,0,0,&region,px,8,16);
        assert(px[0]==255 && !px[2]);
        printf("Window crop, partial clear and wider scissor passed (reuse=%d)\n",bf_pass_reuse);
        if (bf_trace_uploads && bf_pass_reuse) { mtl_set_frame(2700); bf_report(); }
        state_reset(); mtl_tex_release(&window); mtl_tex_release(&wz);
        }
        // A second pass on the scene targets with depth writes off. Depth and stencil are loaded and not written,
        // so they keep their content whether the store is skipped (DM_BROFORCE_STORE_UNWRITTEN) or not.
        mtl_sub_begin(); state_reset(); used=0;
        R.rt=(p_set_rt){.n=1,.color={&color},.depth=&z}; R.has_rt=1;
        state_op(OP_BIND_PROGRAM,&(p_bind_program){.prog=&prog,.stages=3});
        state_op(OP_BIND_VATTR,&(p_bind_vattr){.n=1,.st={0x0a}});
        state_op(OP_BIND_VSTREAM,&(p_bind_vstream){.n=1,.st={{.stride=4}}});
        state_op(OP_BIND_VBUF1,&(p_bind_vbuf1){.addr=vb,.size=4096});
        vp.v[0][2]=W; vp.v[0][3]=H;
        S.ds.dw=0;   // as the game's copy-back passes: the default state leaves depth writes on, which counts as written
        record(OP_VIEWPORTS,&vp,sizeof vp);
        record(OP_SCISSOR,&(p_scissor){0,0,W,H},sizeof(p_scissor));
        record(OP_DRAW_IDX,&tri,sizeof tri);
        record(OP_END,NULL,0);
        unsigned stores=bf_pass_stats.stores_skipped;
        before=g_stat_pass; mtl_exec(commands);
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(g_stat_pass-before==1);
        if (bf_trace_uploads) assert(bf_pass_stats.stores_skipped-stores==(bf_store_unwritten?2:0));
        for (int round=0;round<2;round++) {
            cb=q_cb(); bl=[cb blitCommandEncoder];
            for (int plane=0;plane<2;plane++)
                [bl copyFromTexture:depth sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(100,100,0)
                    sourceSize:MTLSizeMake(1,1,1) toBuffer:ds destinationOffset:plane*256
                    destinationBytesPerRow:256 destinationBytesPerImage:256
                    options:plane?MTLBlitOptionStencilFromDepthStencil:MTLBlitOptionDepthFromDepthStencil];
            [bl endEncoding]; [cb commit]; [cb waitUntilCompleted];
            assert(!cb.error);
            if (!round) {
                assert(*(float *)ds.contents==.25f && ((uint8_t *)ds.contents)[256]==37);
                region=(NVNcopyRegion){.xoffset=100,.yoffset=100,.width=2,.height=2,.depth=1};
                mtl_read_texels(&color,0,0,&region,px,8,16); assert(px[0]==255 && !px[1] && !px[2]);
                // A full depth and stencil clear between two draws of one pass. DM_BROFORCE_INPASS_CLEAR draws
                // it inside the pass; otherwise it closes the pass and becomes the next one's load action.
                mtl_sub_begin(); used=0;
                record(OP_DRAW_IDX,&tri,sizeof tri);
                record(OP_CLEAR_DS,&(p_clear_ds){.depth=.75,.depth_mask=1,.stencil=5,.stencil_mask=255},sizeof(p_clear_ds));
                record(OP_DRAW_IDX,&tri,sizeof tri);
                record(OP_END,NULL,0);
                unsigned clears=bf_pass_stats.inpass_clears;
                before=g_stat_pass; mtl_exec(commands);
                assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
                assert(g_stat_pass-before==(bf_inpass_clear?1:2));
                if (bf_trace_uploads) assert(bf_pass_stats.inpass_clears-clears==(bf_inpass_clear?1:0));
            } else assert(*(float *)ds.contents==.75f && ((uint8_t *)ds.contents)[256]==5);
        }
        printf("Unwritten depth kept and full mid-pass clear passed (skipStore=%d inPassClear=%d)\n",bf_store_unwritten,bf_inpass_clear);
        state_reset(); mtl_tex_release(&color); mtl_tex_release(&z); mtl_tex_release(&out);
    }
    {   // Ordered buffer copies between passes, as blit commands or batched into compute dispatches (DM_NVN_COPY_BATCH): the bytes
        // must come out as if each copy ran alone, in the order given.
        enum { POOL=65536, NPOOL=7 };
        uint8_t *pm[NPOOL]; uint64_t pa[NPOOL];
        for (int i=0;i<NPOOL;i++) { pm[i]=mmap(NULL,POOL,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0); assert(pm[i]!=MAP_FAILED); mtl_pool_add(pm[i],POOL); pa[i]=(uintptr_t)pm[i]; }
        uint8_t *A=pm[0], *B=pm[1]; uint64_t a=pa[0], b=pa[1];
        for (unsigned i=0;i<8192;i++) A[i]=(uint8_t)(i*7+3);
        uint8_t was[8192]; memcpy(was,A,sizeof was);
        uint8_t block[144]; for (unsigned i=0;i<sizeof block;i++) block[i]=(uint8_t)(200-i);
        unsigned long long batches=g_bcb_stat.batches, closed=g_bcb_stat.conflicts;
        mtl_sub_begin();
        mtl_sub_copy(a,b,256);                 // 1: plain
        mtl_sub_copy(b,b+512,256);             // 2: reads what 1 wrote
        mtl_sub_copy(a+256,b+64,64);           // 3: writes over part of 1's destination, after 2 has read it
        mtl_sub_copy(a+700,a+2048,260);        // 4: within one buffer
        mtl_sub_update(block,b+1024,sizeof block);   // 5: an inline update
        mtl_sub_copy(b+1024,a+4096,sizeof block);    // 6: reads the update
        for (unsigned i=0;i<600;i++) mtl_sub_copy(a+4400+4*i,b+8192+8*i,4);   // more copies than one batch holds (sources no earlier copy wrote)
        for (int k=2;k<NPOOL;k++) mtl_sub_copy(a+16*(unsigned)k,pa[k]+32,16);   // more destination buffers than one dispatch takes
        mtl_sub_copy(pa[2]+32,pa[3]+4096,16);  // and a read of one of them
        assert(mtl_wait(mtl_sub_commit(),5000000000ull) && !mtl_last_commit_error());
        assert(!memcmp(A,was,2048));           // the sources are untouched
        assert(!memcmp(B,was,64) && !memcmp(B+64,was+256,64) && !memcmp(B+128,was+128,128));
        assert(!memcmp(B+512,was,256));        // copy 2 saw copy 1, not copy 3
        assert(!memcmp(A+2048,was+700,260));
        assert(!memcmp(B+1024,block,sizeof block) && !memcmp(A+4096,block,sizeof block));
        for (unsigned i=0;i<600;i++) assert(!memcmp(B+8192+8*i,was+4400+4*i,4));
        for (int k=2;k<NPOOL;k++) assert(!memcmp(pm[k]+32,was+16*(unsigned)k,16));
        assert(!memcmp(pm[3]+4096,was+32,16));
        if (g_copy_batch>0) assert(g_bcb_stat.batches>batches && g_bcb_stat.conflicts>=closed+3);
        else assert(g_bcb_stat.batches==batches);
        printf("Ordered buffer copies passed (batch=%d, %llu batches, %llu closed by an overlap)\n",g_copy_batch,g_bcb_stat.batches-batches,g_bcb_stat.conflicts-closed);
    }
    return 0;
} }
