// rp_end() call sites in this file are reported as negative line numbers (bf_end_note).
#undef rp_end
#define rp_end() rp_end_(-__LINE__)
// Legacy Metal adaptation of seedds/nxnative 9164462 (indexed uploads)
// and the redundant-target rule in c7e3d5c. The older backend has no
// Metal 4 resource barriers. Keep its encoder fences and defer only reads
// that can be resolved entirely from direct, non-aliased bindings.
static int bf_overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a <= b ? b-a < n : a-b < m);
}
static const bf_upload *bf_hit(uint64_t a, uint64_t n, int write) {
    for (unsigned i = bf_pending; i; --i) {
        const bf_upload *c = &bf_queue[i-1];
        if (bf_overlap(a,n,c->dst,c->size) || (write && bf_overlap(a,n,c->src,c->size))) return c;
    }
    return NULL;
}
static int bf_attachment(uint64_t a, uint64_t n, uint64_t serial) {
    for (int k = -1; k < R.rt.n; ++k) {
        const tex_t *t = k < 0 ? R.rt.depth : R.rt.color[k];
        if (!t) continue;
        if (serial && serial == t->serial) return 1;
        if (t->mem && (!t->L.size || bf_overlap(a,n,(uintptr_t)t->mem,t->L.size))) return 1;
    }
    return 0;
}
static int bf_texture_ok(unsigned tid) {
    if (!tid) return 1;
    pthread_mutex_lock(&g_rmu);
    const tex_t *t = tid < g_ntreg && g_treg[tid].ok ? &g_treg[tid].t : NULL;
    int ok = t && t->serial && t->d.target != NVN_TEXTURE_TARGET_BUFFER;
    if (ok) {
        uint64_t a = (uintptr_t)t->mem, n = t->L.size;
        ok = !bf_attachment(a,n,t->serial) &&
             (!a || (n && n <= UINT64_MAX-a && !bf_hit(a,n,0) && !ubd_hits(a,a+n)));
    }
    pthread_mutex_unlock(&g_rmu);
    return ok;
}
static bf_reason bf_program_block(NvProg *pr, int check_ranges) {
    if (!pr || !pr->sh[0]) return BF_noShader;
    if (S.tf_on) return BF_feedback;
    if (S.rast_discard) return BF_discard;
    for (int st = 0; st < 6; st++) {
        __unsafe_unretained NvShader *sh = pr->sh[st];
        if (!sh) continue;
        if (st > 1 || sh->stage != st) return BF_stage;
        if (sh->rf.bindless) return BF_bindless;
        for (int i = 0; i < sh->rf.nb; ++i) {
            const nvn_rbind *b = &sh->rf.b[i];
            if (b->rw) return BF_shaderWrite;
            if (b->atom) return BF_shaderAtomic;
            switch (b->kind) {
            case NVN_RB_CBUF: {
                if (b->reg >= 16) return BF_uniformSlot;
                const p_bind_buf *u = &S.ubo[st][b->reg];
                if (check_ranges && u->addr && (!u->size || u->size > UINT64_MAX-255 ||
                    bf_hit(u->addr,(u->size+255ull)&~255ull,0))) return BF_uniformRange;
                break;
            }
            case NVN_RB_TEX:
                if (b->reg >= NTEX) return BF_textureSlot;
                if (b->n > 1) return BF_textureArray;
                if (b->dtt == MTLTextureTypeTextureBuffer) return BF_textureBuffer;
                if (check_ranges && !bf_texture_ok(S.tex[st][b->reg] & 0xfffff)) return BF_textureRange;
                break;
            case NVN_RB_SAMP: case NVN_RB_SAMPT: case NVN_RB_SAMPI:
            case NVN_RB_BORDER: case NVN_RB_SUPPORT: case NVN_RB_C1: break;
            default: return BF_resourceKind;
            }
        }
    }
    return BF_ok;
}
static int bf_program_ok(NvProg *pr, int check_ranges) {
    return bf_program_block(pr,check_ranges) == BF_ok;
}
static bf_reason bf_join_block(void) {
    if (!bf_fast()) return BF_disabled;
    if (!g_enc) return BF_noEncoder;
    if (g_enc_mode) return BF_mode;
    if (g_enc_dual) return BF_dual;
    if (!R.has_rt) return BF_noTarget;
    if (R.rt.n != 1) return BF_targetCount;
    if (!R.rt.color[0]) return BF_noColor;
    if (g_rt_merged) return BF_merged;
    if (g_fz.active) return BF_fused;
    if (g_defer.active) return BF_deferred;
    if (S.tf_on) return BF_feedback;
    if (S.rast_discard) return BF_discard;
    if (bf_pass_block) return bf_pass_block;
    if (tbdr_on()) return BF_tileMode;
    if (bf_generation != atomic_load(&g_pool_gen)) return BF_poolChanged;
    if (bf_reg != atomic_load(&g_reg_gen)) return BF_registryChanged;
    return BF_ok;
}
static int bf_can_join(void) { return bf_join_block() == BF_ok; }

// A shader cache invalidation by itself contains no execution ordering.
// Restrict this case to provisional geometry in a read-only shader pass.
// Other barrier bits, including every order flag, keep their old behavior.
// Both the pre-op check and the actual barrier must agree to keep the pass.
static int bf_keep_shader_barrier(uint32_t bits) {
    const uint32_t shader = NVN_BARRIER_INVALIDATE_SHADER_BIT;
    return bf_shader_barrier && bf_unresolved &&
           (bits == shader || bits == (shader | NVN_BARRIER_INVALIDATE_TEXTURE_BIT)) &&
           bf_can_join();
}

// Only compare numeric ranges already in replay state. The next draw's
// bindings indicate possible use, not proof that a shader reads the bytes.
// Never dereference a guest address, retain a resource or walk future commands.
typedef struct { unsigned index, indexRange, vertex, vertexRange, uniform, other; } bf_bindings;
typedef struct {
    unsigned count, small, medium, large, expired, overflow;
    bf_bindings now, next;
} bf_rejections;
static bf_rejections bf_rejected[BF_reason_count];
static struct bf_probe { uint64_t dst, n; bf_reason reason; } bf_probes[32];
static unsigned bf_probe_count;
static void bf_classify(bf_bindings *b, uint64_t dst, uint64_t n, uint64_t ib, uint64_t bytes) {
    if (!dst || !n || n > UINT64_MAX-dst) { b->other++; return; }
    if (ib == dst) { b->index++; return; }
    if (ib && bf_overlap(dst,n,ib,bytes)) { b->indexRange++; return; }
    int partial = 0;
    for (unsigned i = 0; i < 16; ++i) {
        NVNbufferRange v = S.vbuf[i];
        if (v.address == dst) { b->vertex++; return; }
        if (v.address && bf_overlap(dst,n,v.address,v.size)) partial = 1;
    }
    if (partial) { b->vertexRange++; return; }
    for (unsigned s = 0; s < 2; ++s) for (unsigned i = 0; i < 16; ++i) {
        const p_bind_buf *u = &S.ubo[s][i];
        if (u->addr && bf_overlap(dst,n,u->addr,u->size)) { b->uniform++; return; }
    }
    b->other++;
}
static void bf_probe_copy(bf_reason reason, uint64_t dst, uint64_t n) {
    bf_rejections *r = &bf_rejected[reason];
    r->count++;
    if (n <= 256) r->small++;
    else if (n <= 4096) r->medium++;
    else if (n > 65536) r->large++;
    // The admission test has the previous index address, not its length.
    bf_classify(&r->now,dst,n,bf_index,0);
    if (bf_probe_count == sizeof bf_probes / sizeof *bf_probes) { r->overflow++; return; }
    bf_probes[bf_probe_count++] = (struct bf_probe){dst,n,reason};
}
static void bf_next_draw(const p_draw_idx *d) {
    uint64_t ib = d && !d->ind && !d->mdi_cnt ? d->ibuf : 0;
    uint64_t bytes = ib && d->count > 0 && (unsigned)d->itype <= 2 ? (uint64_t)d->count << d->itype : 0;
    for (unsigned i = 0; i < bf_probe_count; ++i) {
        struct bf_probe p = bf_probes[i];
        bf_classify(&bf_rejected[p.reason].next,p.dst,p.n,ib,bytes);
    }
    bf_probe_count = 0;
}
static void bf_expire_probes(void) {
    while (bf_probe_count) bf_rejected[bf_probes[--bf_probe_count].reason].expired++;
}
static void bf_trace_report(uint64_t frame) {
    bf_expire_probes();
    unsigned total = 0;
    for (unsigned k = 1; k < BF_reason_count; ++k) {
        const bf_rejections *r = &bf_rejected[k];
        if (!r->count) continue;
        total += r->count;
        MLOG("[bf-reject] frame=%llu reason=%s count=%u size0_256=%u size257_4096=%u size4097_65536=%u large=%u "
             "index=%u vertex=%u vertexRange=%u uniform=%u other=%u "
             "nextIndex=%u nextIndexRange=%u nextVertex=%u nextVertexRange=%u nextUniform=%u nextOther=%u expired=%u overflow=%u",
             (unsigned long long)frame,bf_labels[k],r->count,r->small,r->medium,r->count-r->small-r->medium-r->large,r->large,
             r->now.index,r->now.vertex,r->now.vertexRange,r->now.uniform,r->now.other,
             r->next.index,r->next.indexRange,r->next.vertex,r->next.vertexRange,r->next.uniform,r->next.other,r->expired,r->overflow);
    }
    if (g_copy_batch > 0) { MLOG("[copy-batch] frame=%llu batches=%llu dispatches=%llu copies=%llu bytes=%llu closedByOverlap=%llu notWordAligned=%llu belowThreshold=%llu",
             (unsigned long long)frame,(unsigned long long)g_bcb_stat.batches,(unsigned long long)g_bcb_stat.dispatches,(unsigned long long)g_bcb_stat.copies,(unsigned long long)g_bcb_stat.bytes,
             (unsigned long long)g_bcb_stat.conflicts,(unsigned long long)g_bcb_stat.unaligned,(unsigned long long)g_bcb_stat.small); memset(&g_bcb_stat,0,sizeof g_bcb_stat); }
    MLOG("[bf-upload] frame=%llu copies=%u rejected=%u held=%u accounted=%u",
         (unsigned long long)frame,bf_counts.copies,total,bf_counts.held,total+bf_counts.held == bf_counts.copies);
    MLOG("[bf-defer] frame=%llu enabled=%d lateHeld=%u lateMatched=%u lateFlushed=%u "
         "lateDraws=%u lateVertex=%u lateIndex=%u samePass=%u skipped=%u "
         "nonIndexed=%u blockedCopy=%u boundary=%u pending=%u",
         (unsigned long long)frame,bf_defer_geometry,bf_counts.late_held,bf_counts.late_matched,
         bf_counts.late_flushed,bf_counts.late_draws,bf_counts.late_vertex,bf_counts.late_index,
         bf_counts.same_pass,bf_counts.skipped,bf_counts.nonindexed,bf_counts.blocked_copy,
         bf_counts.boundary,__builtin_popcountll(bf_unresolved));
    for (unsigned k=1; k<BF_reason_count; ++k)
        if (bf_fallbacks[k]) MLOG("[bf-fallback] frame=%llu reason=%s count=%u",
                (unsigned long long)frame,bf_labels[k],bf_fallbacks[k]);
    MLOG("[bf-inline] frame=%llu checked16=%u falseHits=%u realHits=%u conflicts=%u "
         "postponed=%u joinedBlits=%u updates=%u hazards=%u",
         (unsigned long long)frame,bf_inline_stats.checked,bf_inline_stats.avoided,
         bf_inline_stats.overlap,bf_inline_stats.conflicts,bf_inline_stats.postponed,
         bf_inline_stats.joined,bf_inline_stats.updates,bf_inline_stats.hazards);
    memset(&bf_inline_stats,0,sizeof bf_inline_stats);
    MLOG("[bf-barrier] frame=%llu enabled=%d shader=%u combined=%u texture=%u "
         "other=%u otherBits=%#x kept=%u samePassDraws=%u flushed=%u",
         (unsigned long long)frame,bf_shader_barrier,bf_counts.bar_shader,bf_counts.bar_both,
         bf_counts.bar_texture,bf_counts.bar_other,bf_counts.bar_other_bits,
         bf_counts.bar_kept,bf_counts.bar_draws,bf_counts.bar_flushed);
    if (bf_write_ranges) {
        MLOG("[bf-writes] frame=%llu writes=%u peakRanges=%u checks=%u clear=%u "
             "current=%u inFlight=%u unknown=%u clearAfterPage=%u indexChecks=%u "
             "indexCurrent=%u indexInFlight=%u indexUnknown=%u",
             (unsigned long long)frame,bf_wr.writes,bf_wr.peak,bf_wr.checks,bf_wr.clear,
             bf_wr.current,bf_wr.prior,bf_wr.unknown,bf_wr.rescued,bf_wr.scans,
             bf_wr.scan_current,bf_wr.scan_prior,bf_wr.scan_unknown);
        memset(&bf_wr,0,sizeof bf_wr);
    }
    memset(bf_fallbacks,0,sizeof bf_fallbacks);
    memset(bf_rejected,0,sizeof bf_rejected);
}

// All pend_add writes are also registered in bf_live before encoding.
// The legacy fixed-size pending list remains in use by unrelated paths.
// Keep CPU index reads and forwarded GPU reads under the same fence rule.
static bf_reason bf_source_block(uint64_t a, uint64_t n, int index_scan) {
    if (!bf_write_ranges) {
        if (bf_pages(a,n,0)) return BF_pageWritten;
        return pend_hits(a,n) ? BF_srcPending : BF_ok;
    }
    uint64_t done=atomic_load_explicit(&g_done,memory_order_acquire);
    bfw_status status=bfw_query(&bf_live,a,n,done);
    if (bf_trace_uploads) {
        if (index_scan) {
            bf_wr.scans++;
            bf_wr.scan_current += status==BFW_CURRENT;
            bf_wr.scan_prior += status==BFW_IN_FLIGHT;
            bf_wr.scan_unknown += status==BFW_UNKNOWN;
        } else {
            bf_wr.checks++;
            bf_wr.clear += status==BFW_CLEAR;
            bf_wr.current += status==BFW_CURRENT;
            bf_wr.prior += status==BFW_IN_FLIGHT;
            bf_wr.unknown += status==BFW_UNKNOWN;
            if (status==BFW_CLEAR && bf_pages(a,n,0)) bf_wr.rescued++;
        }
    }
    switch (status) {
    case BFW_CLEAR: return BF_ok;
    case BFW_CURRENT: return BF_srcPending;
    case BFW_IN_FLIGHT: return BF_srcInFlight;
    default: return BF_writeUnknown;
    }
}

static bf_reason bf_attempt(uint64_t src, uint64_t dst, uint64_t n) {
    bf_reason reason = bf_join_block();
    if (reason) return reason;
    if (bf_pending >= bf_queue_limit()) return BF_queueFull;
    if (!n) return BF_empty;
    if (n > 65536) return BF_large;
    if (src & 3) return BF_unalignedSrc;
    if (dst & 3) return BF_unalignedDst;
    if (n > UINT64_MAX-src) return BF_srcOverflow;
    if (n > UINT64_MAX-dst) return BF_dstOverflow;
    if (bf_overlap(src,n,dst,n)) return BF_overlap;
    if (ubd_hits(dst,dst+n)) return BF_uniformPending;
    if (bf_attachment(src,n,0)) return BF_srcAttachment;
    if (bf_attachment(dst,n,0)) return BF_dstAttachment;
    // Broforce uploads a new sprite stream before binding it. Keep a
    // provisional copy in the existing bounded queue, subject to every
    // source, destination and pass hazard check used by pre-bound uploads.
    int late = 0;
    if (dst != bf_index) {
        unsigned s = 0;
        while (s < 16 && S.vbuf[s].address != dst) ++s;
        if (s == 16) {
            if (!bf_defer_geometry) return BF_unbound;
            late = 1;
        }
    }
    bf_counts.candidate++;
    reason=bf_source_block(src,n,0);
    if (reason) { bf_counts.source_busy++; return reason; }
    for (unsigned i = 0; i < bf_pending; i++)
        if (bf_overlap(dst,n,bf_queue[i].src,bf_queue[i].size)) return BF_queuedRead;
    uint64_t so, offset;
    void *from, *to;
    if (!mtl_addr(src,n,&from,&so)) return BF_srcMap;
    if (!mtl_addr(dst,n,&to,&offset)) return BF_dstMap;
    if (!bf_can_join()) return BF_passChanged;
    if (late) {
        bf_unresolved |= UINT64_C(1) << bf_pending;
        bf_counts.late_held++;
    }
    pend_add(dst,n);
    bf_queue[bf_pending++] = (bf_upload){src,dst,n,so,offset,(__bridge id<MTLBuffer>)from,(__bridge id<MTLBuffer>)to};
    bf_counts.held++;
    if (bf_trace_uploads && bf_wide_queue) {
        if (bf_pending > bf_pass_stats.peak_queue) bf_pass_stats.peak_queue = bf_pending;
        bf_pass_stats.over32 += bf_pending > BF_QUEUE_BASE;
    }
    return BF_ok;
}
static int bf_try_upload(uint64_t src, uint64_t dst, uint64_t n) {
    bf_counts.copies++;
    if (g_enc) bf_counts.active++;
    bf_reason reason = bf_attempt(src,dst,n);
    if (reason && bf_unresolved) bf_counts.blocked_copy++;
    if (bf_trace_uploads && reason) bf_probe_copy(reason,dst,n);
    return reason == BF_ok;
}

// Only examine a bounded, CPU-authored index range when a vertex stream
// binds a larger buffer than the portion written by its latest upload.
static int bf_last_index(const p_draw_idx *d, uint64_t *last) {
    uint64_t n = (uint64_t)d->count << d->itype;
    void *buf; uint64_t off;
    if (n > 65536 || !d->ibuf || bf_source_block(d->ibuf,n,1) ||
        !mtl_addr(d->ibuf,n,&buf,&off)) return 0;
    id<MTLBuffer> ib = (__bridge id<MTLBuffer>)buf;
    if (ib.storageMode != MTLStorageModeShared || !ib.contents || d->base_vertex < 0) return 0;
    const uint8_t *p = (const uint8_t *)ib.contents + off;
    unsigned width = 1u << d->itype;
    uint32_t top = 0;
    for (int i = 0; i < d->count; i++, p += width) {
        uint32_t v = 0;
        memcpy(&v,p,width);
        if (v > top) top = v;
    }
    *last = (uint64_t)top + d->base_vertex;
    return *last < UINT32_MAX;
}
// Resolve a binding that may cover a whole arena even though this draw
// fetches only the beginning of it. A newer partial write caps the usable
// prefix. A draw crossing the cap must see the ordered copies instead.
static const bf_upload *bf_stream_prefix(NVNbufferRange v, uint64_t *available) {
    uint64_t cap = v.size;
    for (unsigned i=bf_pending; i; --i) {
        const bf_upload *c = &bf_queue[i-1];
        if (!bf_overlap(v.address,cap,c->dst,c->size)) continue;
        if (c->dst > v.address) {
            cap = c->dst-v.address;
            continue;
        }
        uint64_t n = c->size-(v.address-c->dst);
        *available = n < cap ? n : cap;
        return c;
    }
    *available = cap;
    return NULL;
}
typedef struct {
    NVNbufferRange vertex[16];
    unsigned mask;
    uint64_t vertices, indices;
} bf_inputs_t;
static bf_reason bf_inputs(p_draw_idx *d, bf_inputs_t *out) {
    if (d->ind || d->mdi_cnt || d->prim != NVN_DRAW_PRIMITIVE_TRIANGLES || d->count <= 0 ||
        (d->itype != 1 && d->itype != 2) || !d->ibuf || !S.prog) return BF_drawShape;
    bf_reason reason = bf_join_block();
    if (reason) return reason;
    __unsafe_unretained NvProg *pr = prog_get(S.prog);
    reason = bf_program_block(pr,1);
    if (reason) return reason;
    uint64_t bytes = (uint64_t)d->count << d->itype;
    if (bytes > UINT64_MAX-d->ibuf) return BF_indexRange;
    const bf_upload *c = bf_hit(d->ibuf,bytes,0);
    if (c) {
        if (d->ibuf < c->dst || bytes > c->size-(d->ibuf-c->dst)) return BF_indexRange;
        d->ibuf = c->src + (d->ibuf-c->dst);
        out->indices = UINT64_C(1) << (c-bf_queue);
    }
    const nvn_refl *rf = &pr->sh[0]->rf;
    uint64_t last = UINT64_MAX;
    for (int v = 0; bf_pending && v < rf->nv; ++v) {
        int a = rf->v[v].nvn;
        if (a >= S.nattr || a >= 16 || !S.attr[a].fmt) continue;
        unsigned st = S.attr[a].stream;
        if (st >= 16 || st >= S.nstream) return BF_streamSlot;
        NVNbufferRange stream = S.vbuf[st];
        if (!stream.address || !stream.size) continue;
        if (stream.size > UINT64_MAX-stream.address) return BF_streamRange;
        uint64_t available;
        c = bf_stream_prefix(stream,&available);
        if (!c) {
            if (available < stream.size) return BF_streamRange;
            continue;
        }
        if (S.stream[st].divisor) return BF_instanceStream;
        if (d->base_vertex < 0) return BF_vertexRange;
        if (stream.size > available) {
            if (last == UINT64_MAX && !bf_last_index(d,&last)) return BF_indexScan;
            static const uint8_t widths[12] = {1,1,1,1,2,2,2,2,2,4,4,4};
            unsigned fmt = S.attr[a].fmt-1;
            if (fmt >= 48 || !S.stream[st].stride) return BF_vertexFormat;
            if (last > available/S.stream[st].stride) return BF_vertexRange;
            uint64_t end = last*S.stream[st].stride + S.attr[a].offset + widths[fmt%12]*(1+fmt/12);
            if (end > available) return BF_vertexRange;
            stream.size = available;
        }
        stream.address = c->src + (stream.address-c->dst);
        out->vertex[st] = stream;
        out->mask |= 1u << st;
        out->vertices |= UINT64_C(1) << (c-bf_queue);
    }
    // An unrecognized upload (for example uniform data) must land in
    // memory before the draw. Do not infer use from a stale binding.
    if (bf_unresolved & ~(out->vertices | out->indices)) return BF_notGeometry;
    return bf_join_block();
}
static void bf_draw_indexed(const p_draw_idx *d) {
    p_draw_idx local = *d;
    NVNbufferRange saved[16];
    bf_inputs_t in;
    in.mask = in.vertices = in.indices = 0;
    bf_reason reason = bf_inputs(&local,&in);
    if (reason) {
        bf_counts.misses++;
        if (bf_trace_uploads) bf_fallbacks[reason]++;
        rp_end();
        draw(NULL,d);
        return;
    }
    uint64_t pass = g_stat_pass;
    uint64_t late = bf_unresolved;
    int carried = bf_carried;
    bf_carried = 0;
    bf_counts.late_matched += __builtin_popcountll(late);
    bf_unresolved = 0;
    for (unsigned m = in.mask; m; m &= m-1) {
        int st = __builtin_ctz(m);
        saved[st] = S.vbuf[st]; S.vbuf[st] = in.vertex[st];
    }
    const uint8_t *next = g_exec_next;
    g_exec_next = NULL;
    const p_draw_idx *watch = bf_watch;
    int redirected = in.mask || in.indices;
    bf_watch = redirected ? &local : NULL;
    draw(NULL,&local);
    if (redirected && !bf_watch) {
        bf_counts.forwarded++;
        if (late) {
            bf_counts.late_draws++;
            if (late & in.vertices) bf_counts.late_vertex++;
            if (late & in.indices) bf_counts.late_index++;
            if (g_enc && pass == g_stat_pass) bf_counts.same_pass++;
        }
    } else if (redirected) bf_counts.skipped++;
    if (carried) {
        if (late && redirected && !bf_watch && g_enc && pass == g_stat_pass) bf_counts.bar_draws++;
        else bf_counts.bar_flushed++;
    }
    bf_watch = watch;
    g_exec_next = next;
    for (unsigned m = in.mask; m; m &= m-1) {
        int st = __builtin_ctz(m);
        S.vbuf[st] = saved[st];
    }
    if (g_enc && pass != g_stat_pass) rp_end();
}

// Some passes start with vertex and index uploads, invalidate caches,
// then upload a uniform before drawing. Only extend the open buffer blit
// across pure invalidations and state binds. The draw still waits on the
// original encoder fence, and all copies keep their original order.
static int bf_defer_blit_end(uint32_t bits) {
    const uint32_t allowed = NVN_BARRIER_INVALIDATE_TEXTURE_BIT | NVN_BARRIER_INVALIDATE_SHADER_BIT;
    if (!bf_batch_updates || !g_blit || g_enc || !bits || (bits & ~allowed) ||
        bf_blit_incomplete || !g_bw_n || g_bw_n >= BW_MAX) return 0;
    if (!bf_blit_hold) {
        bf_blit_hold = 1;
        if (bf_trace_uploads) bf_inline_stats.postponed++;
    }
    return 1;
}
static void bf_before_command(unsigned op, const void *a, uint32_t size) {
    if (!g_blit) { bf_blit_hold = 0; return; }
    switch (op) {
    case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_TEX: case OP_BIND_TEX1:
    case OP_BIND_SAMP: case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF:
    case OP_BIND_VBUF1: case OP_BIND_UBO: case OP_BIND_UBO_SMALL: case OP_STENCIL:
    case OP_POLY_OFFSET: case OP_BARRIER: // OP_BARRIER tests its full mask again.
        return;
    case OP_UPDATE_UB: {
        if (size < 24 || bf_blit_incomplete || g_bw_n >= BW_MAX) break;
        uint64_t words[2]; memcpy(words,a,sizeof words);
        uint64_t lo=words[0], n=words[1];
        if (!lo || !n || n>size-24 || n>UINT64_MAX-lo) break;
        uint64_t hi=lo+n;
        int hit=bw_hit(lo,hi);
        for (int j=0; j<g_bw_n && !hit; j++)
            hit = lo < bf_read_hi[j] && bf_read_lo[j] < hi;
        if (hit) {
            if (bf_trace_uploads) bf_inline_stats.hazards++;
            break;
        }
        if (bf_trace_uploads) {
            if (bf_blit_hold==1) bf_inline_stats.joined++;
            bf_inline_stats.updates++;
        }
        bf_blit_hold=2;
        return;
    }
    }
    enc_b_end(g_blit);
    g_blit=nil;
    bf_blit_hold=0;
}
static void bf_boundary(unsigned op, const void *a, uint32_t size) {
    switch (op) {
    case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_TEX: case OP_BIND_TEX1:
    case OP_BIND_SAMP: case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF:
    case OP_BIND_VBUF1: case OP_BIND_UBO: case OP_BIND_UBO_SMALL: case OP_SCISSOR:
    case OP_STENCIL: case OP_POLY_OFFSET: case OP_VIEWPORTS: case OP_DEPTH_RANGE:
    case OP_DEPTH_CLAMP: case OP_BLEND_COLOR: case OP_DRAW_IDX: case OP_COPY_B2B:
    case OP_CALL: case OP_JUMP: case OP_BEGIN: return;
    case OP_END: if (g_ret_n) return; break;
    case OP_UPDATE_UB: {
        uint64_t words[2]; memcpy(words,a,sizeof words);
        if (!bf_hit(words[0],words[1],1)) return;
        break;
    }
    case OP_BARRIER: {
        uint32_t bits; memcpy(&bits,a,4);
        if (bf_trace_uploads && bf_unresolved && bits) {
            switch (bits) {
            case NVN_BARRIER_INVALIDATE_SHADER_BIT: bf_counts.bar_shader++; break;
            case NVN_BARRIER_INVALIDATE_TEXTURE_BIT: bf_counts.bar_texture++; break;
            case NVN_BARRIER_INVALIDATE_SHADER_BIT | NVN_BARRIER_INVALIDATE_TEXTURE_BIT:
                bf_counts.bar_both++; break;
            default: bf_counts.bar_other++; bf_counts.bar_other_bits |= bits; break;
            }
        }
        if (!bits || bits == NVN_BARRIER_INVALIDATE_TEXTURE_BIT || bf_keep_shader_barrier(bits)) return;
        break;
    }
    case OP_CLEAR_DS:
        // A crop-only depth/stencil clear already uses clear_ds_tri. Keep
        // this in the window encoder only when no upload needs ordering.
        if (bf_window_pass && !bf_pending && bf_can_join() && R.rt.depth &&
            g_pass.hd && g_pass.hs && !g_rc_skip &&
            !scissor_full(R.rt.depth,&R.rt.dview,R.rt.has_dview)) {
            if (bf_trace_uploads) bf_pass_stats.window_clears++;
            return;
        }
        // DM_BROFORCE_INPASS_CLEAR: the handler draws a full clear inside this pass (see OP_CLEAR_DS in mtl_exec),
        // under the same conditions as there. Queued uploads stay queued: the clear reads none of them.
        if (bf_inpass_clear && bf_can_join() && R.rt.depth && !g_rc_skip) {
            const p_clear_ds *c = a;
            if ((!c->depth_mask || g_pass.hd) && (!((unsigned)c->stencil_mask & 0xff) || g_pass.hs)) return;
        }
        break;
    case OP_SET_RT: if (bf_can_join() && rt_same(&R.rt,a)) return; break;
    case OP_DRAW: {
        p_draw tmp;
        const p_draw *d = draw_rec(a,size,&tmp);
        if (!bf_pending && bf_can_join() && S.prog && !d->ind && !d->mdi_cnt &&
            bf_program_ok(prog_get(S.prog),1)) return;
        break;
    }
    }
    if (bf_unresolved) {
        if (op == OP_DRAW) bf_counts.nonindexed++;
        else bf_counts.boundary++;
    }
    bf_counts.ended++;
    if (bf_trace_uploads) switch (op) {
    case OP_SET_RT: bf_end_ops.set_rt++; break;
    case OP_DRAW: bf_end_ops.draw++; break;
    case OP_UPDATE_UB: bf_end_ops.update_ub++; break;
    case OP_BARRIER: bf_end_ops.barrier++; break;
    case OP_CLEAR_COLOR: case OP_CLEAR_DS: bf_end_ops.clear++; break;
    case OP_END: bf_end_ops.end++; break;
    default: bf_end_ops.other++; bf_end_ops.other_op = op; break;
    }
    rp_end();
}
static void bf_report(void) {
    static uint64_t start;
    uint64_t frame = atomic_load(&g_cur_frame);
    if (frame < start + 300) return;
    MLOG("[broforce] frame=%llu span=%llu draws=%u passes=%u copies=%u held=%u forwarded=%u "
         "fallback=%u sameRT=%u textureBarriers=%u orderedEnds=%u superseded=%u "
         "inPass=%u candidates=%u busy=%u barriers=%u bits=%#x",
         (unsigned long long)frame,(unsigned long long)(frame-start),bf_counts.draws,
         bf_counts.passes,bf_counts.copies,bf_counts.held,bf_counts.forwarded,bf_counts.misses,
         bf_counts.same_rt,bf_counts.invalidate,bf_counts.ended,bf_counts.coalesced,
         bf_counts.active,bf_counts.candidate,bf_counts.source_busy,bf_counts.boundaries,bf_counts.barrier_bits);
    if (bf_trace_uploads) bf_trace_report(frame);
    if (bf_trace_uploads) {
        MLOG("[bf-pass] frame=%llu windowPasses=%u windowSplits=%u windowClears=%u over32=%u peakQueue=%u "
             "storesSkipped=%u storeSkippedMB=%.1f inPassClears=%u",
             (unsigned long long)frame,bf_pass_stats.window_passes,bf_pass_stats.window_splits,
             bf_pass_stats.window_clears,bf_pass_stats.over32,bf_pass_stats.peak_queue,
             bf_pass_stats.stores_skipped,bf_pass_stats.store_bytes_skipped/1048576.0,bf_pass_stats.inpass_clears);
        memset(&bf_pass_stats,0,sizeof bf_pass_stats);
        // The ten busiest rp_end() call sites of the window: L<line> in nvn_mtl_legacy.inc, u<line> in this file.
        char sites[320]; size_t o = 0; unsigned total = bf_end_other;
        for (int i = 0; i < BF_END_SITES && bf_end_sites[i].line; i++) total += bf_end_sites[i].n;
        sites[0] = 0;
        for (int k = 0; k < 10 && o < sizeof sites; k++) {
            int best = -1;
            for (int i = 0; i < BF_END_SITES && bf_end_sites[i].line; i++)
                if (bf_end_sites[i].n && (best < 0 || bf_end_sites[i].n > bf_end_sites[best].n)) best = i;
            if (best < 0) break;
            int line = bf_end_sites[best].line;
            int w = snprintf(sites+o,sizeof sites-o," %s%d=%u",line < 0 ? "u" : "L",line < 0 ? -line : line,bf_end_sites[best].n);
            if (w < 0) break;
            o += (size_t)w; bf_end_sites[best].n = 0;
        }
        MLOG("[bf-ends] frame=%llu passEnds=%u sites:%s | boundary setRT=%u draw=%u updateUB=%u barrier=%u clear=%u end=%u other=%u otherOp=%u",
             (unsigned long long)frame,total,sites,bf_end_ops.set_rt,bf_end_ops.draw,bf_end_ops.update_ub,
             bf_end_ops.barrier,bf_end_ops.clear,bf_end_ops.end,bf_end_ops.other,bf_end_ops.other_op);
        memset(bf_end_sites,0,sizeof bf_end_sites); bf_end_other = 0; memset(&bf_end_ops,0,sizeof bf_end_ops);
    }
    if (bf_trace_uploads && bf_half_scene) {
        MLOG("[bf-scene] frame=%llu scaledPasses=%u scaledDraws=%u depth=%u native720=%u transfers=%u",
             (unsigned long long)frame, bf_scene.passes, bf_scene.draws, bf_scene.depth,
             bf_scene.full, bf_scene.transfers);
        memset(&bf_scene,0,sizeof bf_scene);
    }
    start = frame;
    memset(&bf_counts,0,sizeof bf_counts);
}
#undef rp_end
#define rp_end() rp_end_(__LINE__)
