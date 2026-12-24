// Part of hle_nvn.c: the queue's submissions, the window and its frames. Pacing follows vsync as on the console: the game blocks in AcquireTexture,
// never in PresentTexture (which it calls holding locks), and every frame it presents is shown, in order, for its own present interval.

NVN(nvnQueueSubmitCommands, void, NVNqueue *q, int n, const NVNcommandHandle *h) {
    (void)q; const uint64_t *lists = (const uint64_t *)h;
    gfx_enter();
    mtl_sub_begin(); mtl_sub_index(lists, n); mtl_sub_snapshot(lists, n);
    for (int i = 0; i < n; i++) { nvn_exec_rest(lists + i + 1, n - i - 1); nvn_exec((const uint8_t *)lists[i]); }
    nvn_exec_rest(NULL, 0);
    mtl_sub_commit();
    gfx_leave();
}
NVN(nvnQueueFinish, void, NVNqueue *q) { (void)q; gfx_enter(); mtl_finish(); mtl_wb_fence_done(); gfx_leave(); }

// ---------- Window ----------
#define WB(b) ((win_builder_t *)(b))
NVN(nvnWindowBuilderSetDefaults, void, NVNwindowBuilder *b) { *WB(b) = (win_builder_t){.dev = WB(b)->dev, .interval = 1}; }
NVN(nvnWindowBuilderSetDevice, void, NVNwindowBuilder *b, NVNdevice *d) { WB(b)->dev = d; }
NVN(nvnWindowBuilderSetNativeWindow, void, NVNwindowBuilder *b, NVNnativeWindow w) { WB(b)->native = w; }
NVN(nvnWindowBuilderSetTextures, void, NVNwindowBuilder *b, int n, NVNtexture *const *t) {
    if (n < 1 || n > 4) die("WindowBuilderSetTextures: %d textures", n);
    WB(b)->ntex = n; for (int i = 0; i < n; i++) WB(b)->tex[i] = t[i];
}
NVN(nvnWindowBuilderSetPresentInterval, void, NVNwindowBuilder *b, int v) { WB(b)->interval = v; }
NVN(nvnWindowBuilderSetNumActiveTextures, void, NVNwindowBuilder *b, int n) { WB(b)->nactive = n; }
NVN(nvnWindowInitialize, NVNboolean, NVNwindow *w, const NVNwindowBuilder *b) {
    const win_builder_t *s = (const win_builder_t *)b; win_t *o = (win_t *)w;
    *o = (win_t){.magic = MAGIC('W', 'I', 'N', 'D'), .native = s->native, .ntex = s->ntex, .interval = s->interval,
                 .nactive = s->nactive > 0 && s->nactive <= s->ntex ? s->nactive : s->ntex};
    memcpy(o->tex, s->tex, sizeof o->tex);
    LOG("[nvn] window: %d textures of %ux%u, format %#x, present interval %d", o->ntex, CTX(o->tex[0])->d.width, CTX(o->tex[0])->d.height, CTX(o->tex[0])->d.format, o->interval);
    return 1;
}
NVN(nvnWindowGetPresentInterval, int, const NVNwindow *w) { return ((const win_t *)w)->interval; }
NVN(nvnWindowSetPresentInterval, void, NVNwindow *w, int v) { ((win_t *)w)->interval = v; }
NVN(nvnWindowSetCrop, void, NVNwindow *w, int x, int y, int ww, int hh) {
    win_t *o = (win_t *)w; int v[4] = {x, y, ww, hh};
    if (memcmp(o->crop, v, sizeof v)) LOG("[nvn] window crop %d,%d %dx%d", x, y, ww, hh);
    memcpy(o->crop, v, sizeof v); dm_touch_screen(ww, hh);
}
NVN(nvnWindowGetCrop, void, const NVNwindow *w, NVNrectangle *r) { const win_t *o = (const win_t *)w; *r = (NVNrectangle){o->crop[0], o->crop[1], o->crop[2], o->crop[3]}; }

// ---------- Frames ----------
enum { REFRESH_HZ = 60, READ_LATE = 8 };   // READ_LATE: a frame's GPU and on-screen times are read this many frames later
static uint64_t g_frame;
static perfline g_perf;
uint64_t dm_nvn_frame_count(void) { return g_frame; }
int dm_perf_line(char *out, size_t n) { return perfline_fmt(&g_perf, now_ns(), out, n); }

// Refreshes a frame stays on screen: the game's present interval, at least the one that holds the player's frame rate (30 fps: 2)
static int frame_interval(const win_t *o) { return nvn_hold_interval(o->interval, REFRESH_HZ, nvn_pace_hold(mtl_fps_target())); }
static uint64_t frame_period_ns(const win_t *o) { return (uint64_t)frame_interval(o) * 1000000000ull / REFRESH_HZ; }

static void sleep_until_ns(uint64_t deadline) {
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    uint64_t now = now_ns(); if (deadline > now) mach_wait_until(mach_absolute_time() + (deadline - now) * tb.denom / tb.numer);
}
// The game's main thread declares its deadline to the scheduler: a quarter of the frame's period of work each period. Going over it costs nothing
// (XNU only ends that period's deadline)
static void declare_deadline(uint64_t period) {
    static uint64_t declared; if (declared == period) return;
    declared = period; if (!dm_self_deadline(period, period / 4)) LOG("[nvn] the frame deadline was not accepted");
}
NVN(nvnWindowAcquireTexture, NVNwindowAcquireTextureResult, NVNwindow *w, NVNsync *s, int *idx) {
    win_t *o = (win_t *)w; int i = *idx = o->next++ % o->nactive; uint64_t period = frame_period_ns(o);
    declare_deadline(period);
    mtl_link_set_interval(frame_interval(o));
    if (!mtl_link_active() || !mtl_link_wait_tick(2 * period)) sleep_until_ns(o->avail[i]);   // the display link's tick; our own clock without one
    mtl_present_wait(o->ticket[i]);                    // the texture's last present is committed: the display path no longer reads it
    if (s) sync_fence_store((sync_t *)s, 0);           // so its sync is ready; later work on the texture is ordered after the present on the one queue
    return NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS;
}
NVN(nvnQueueAcquireTexture, NVNqueueAcquireTextureResult, NVNqueue *q, NVNwindow *w, int *idx) { (void)q; return (NVNqueueAcquireTextureResult)h_nvnWindowAcquireTexture(w, NULL, idx); }

static void measure_frame(uint64_t ticket) {
    static uint64_t tickets[READ_LATE];
    uint64_t late = tickets[g_frame % READ_LATE]; tickets[g_frame % READ_LATE] = ticket;
    perfline_frame(&g_perf, now_ns());
    if (g_frame < READ_LATE) return;
    double gpu = mtl_gpu_ms(g_frame - READ_LATE), shown = late ? mtl_presented_time(late) : 0;
    if (gpu >= 0) perfline_gpu(&g_perf, gpu);
    perfline_screen(&g_perf, shown > 0 ? (uint64_t)(shown * 1e9) : 0);
}
NVN(nvnQueuePresentTexture, void, NVNqueue *q, NVNwindow *w, int idx) {
    (void)q; win_t *o = (win_t *)w; uint64_t period = frame_period_ns(o);
    if (idx < 0 || idx >= o->ntex) { LOG("[red] PresentTexture: texture %d of %d", idx, o->ntex); return; }
    gfx_enter(); o->ticket[idx] = mtl_present(CTX(o->tex[idx]), (double)period / 1e9, o->crop); gfx_leave();   // enqueued; the submission is already committed
    measure_frame(o->ticket[idx]);
    mtl_set_frame(++g_frame); dm_guest_frame_tick();
    uint64_t now = now_ns(); nvn_pacer p = {o->pace};
    o->avail[idx] = now + nvn_pace(&p, now, period) + period; o->pace = p.target;   // free again once shown for its period
#if TARGET_OS_OSX   // a runaway host took the whole Mac into a kernel panic twice
    if (g_frame % 60 == 0 && dm_footprint() >> 30 >= 24) die("memory watchdog: over 24 GB at frame %llu", (unsigned long long)g_frame);
#endif
}
