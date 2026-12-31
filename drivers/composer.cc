// HarmonyOS x86_64 DisplayComposerVdiImpl sending composited layers to host SDL2 mshdisp.
#include "link.h"
#include "ohos.h"

enum { OK=0, FAIL=-1, BAD=-3, UNSUPPORTED=-5 };
enum { CLIENT=0, DEVICE=1 };
#define LOG(l, ...) HiLogPrint(3, l, 0xD001400, "mshdisp", __VA_ARGS__)

struct Rect { int x, y, w, h; };
struct Mode { int w, h; u32 rate; int id; };
struct ModeExt { int w, h; u32 rate; int id; u64 group; };
struct Cap { u64 name[3]; int type; u32 phyw, phyh, layers, virt; bool wb; u32 nprop; Vec<u64> props; };
struct Layer { bool used, wanted_client, told; int type; Rect dst, crop; u32 z; int fence; NB nb; bool has; int last; u32 alpha, blend, color; int tr; float over; };
enum { MAXL = 12 };
struct Frame { NB nb; int fence; u64 seq; u32 n; PL l[MAXL]; int fences[MAXL]; float over[MAXL]; };
typedef void (*vblank_t)(u32, u64, void*);
typedef void (*hot_t)(u32, bool, void*);
typedef void (*mode_t_)(u32, u64, void*);

struct Disp {
    u32 id = 0; Ctx* c = nullptr;
    int SW = 1440, SH = 960, HZ = 60, DPI = 160;
    pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t CV = PTHREAD_COND_INITIALIZER;
    bool started = false;
    Layer L[65]; NB fb; int fbfence = -1; bool hasfb = false, use_layer = false;
    u32 shown = 0, nstack = 0, stack[MAXL]; u32 power = 0, light = 255;
    Frame Qf[16]; u32 qh = 0, qt = 0; bool vson = false; u64 frames = 0, sig = 0;
};
static Disp Ds[1];
static u64 vsync_last;

static void put(DMsg& m, const PL& p, int fence, int* fds, int& nf) {
    DLayer& d = m.l[m.n++]; memset(&d, 0, sizeof d);
    d.ino = p.nb.off; memcpy(d.dst, p.dst, 16); memcpy(d.crop, p.crop, 16);
    d.alpha = (float)p.alpha / 255.0f; d.fmt = p.nb.fmt;
    d.flags = p.flags | (p.blend == 0 || p.nb.fmt == 11 || p.nb.fmt == 3 ? 2 : 0);
    d.color = p.color; d.fence = -1;
    d.w = p.nb.w; d.h = p.nb.h; d.stride = p.nb.stride;
    if (fence >= 0) { d.fence = nf; fds[nf++] = fence; }
}

static void* show(void* of) {
    Disp& D = *(Disp*)of;
    pthread_mutex_lock(&D.M);
    for (;;) {
        while (D.qh == D.qt) pthread_cond_wait(&D.CV, &D.M);
        Frame f = D.Qf[D.qt & 15];
        pthread_mutex_unlock(&D.M);
        DMsg m; memset(&m, 0, D_HEAD);
        m.type = D_SHOW; m.seq = f.seq; m.w = D.SW; m.h = D.SH;
        int fds[D_MAXL + 1], nf = 0;
        if (f.n) {
            for (u32 i = 0; i < f.n; i++) { put(m, f.l[i], f.fences[i], fds, nf); m.l[m.n - 1].over = f.over[i]; }
        } else {
            PL p; memset(&p, 0, sizeof p); p.nb = f.nb;
            p.dst[2] = D.SW; p.dst[3] = D.SH; p.crop[2] = (int)f.nb.w; p.crop[3] = (int)f.nb.h;
            p.alpha = 255; p.flags = 2;
            put(m, p, f.fence, fds, nf); m.l[0].over = f.over[0];
        }
        if (!d_send(D.c->s, m, D_HEAD + m.n * sizeof(DLayer), fds, nf)) seq_done(*D.c, f.seq);
        for (int i = 0; i < nf; i++) close(fds[i]);
        pthread_mutex_lock(&D.M); D.qt++; pthread_cond_broadcast(&D.CV);
    }
    return nullptr;
}

static pthread_mutex_t VM = PTHREAD_MUTEX_INITIALIZER;
static vblank_t vb; static void* vbd; static u32 vseq;
static void tick(u64 t) {
    vsync_last = now();
    if (!__atomic_load_n(&Ds[0].vson, __ATOMIC_RELAXED)) return;
    pthread_mutex_lock(&VM); if (vb) vb(++vseq, t, vbd); pthread_mutex_unlock(&VM);
}
static void* answers(void* of) {
    Disp& D = *(Disp*)of; Ctx& c = *D.c; DMsg m;
    while (d_recv(c.s, m, nullptr)) {
        if (m.type == D_VSYNC) tick(m.seq);
        else if (m.type == D_DONE) seq_done(c, m.seq);
    }
    LOG(6, "screen 0: host mshdisp disconnected");
    for (;;) { seq_done(c, c.submits); usleep(100000); }
    return nullptr;
}
static void* beat(void*) { for (;;) { usleep(33000); if (now() - vsync_last > 100000000ull) tick(now()); } return nullptr; }

static bool open_screen(Disp& D) {
    Ctx& c = *D.c; if (c.s < 0) c.s = d_connect();
    if (c.s < 0) return false;
    DMsg m; memset(&m, 0, D_HEAD); m.type = D_DISPLAY; m.n = 0;
    if (!d_send(c.s, m, D_HEAD, nullptr, 0) || !d_recv(c.s, m, nullptr) || m.type != D_HELLO) return false;
    D.SW = m.w; D.SH = m.h; D.HZ = m.hz; D.DPI = m.dpi;
    return true;
}

static int start() {
    Disp& D = Ds[0];
    pthread_mutex_lock(&D.M);
    for (int i = 0; !D.started && i < 50; i++) {
        D.c = &X;
        if (!up() || !open_screen(D)) { usleep(100000); continue; }
        D.started = true;
        pthread_t t;
        pthread_create(&t, 0, show, &D);
        pthread_create(&t, 0, answers, &D);
        pthread_create(&t, 0, beat, 0);
        LOG(4, "screen 0 ready: %{public}dx%{public}d @ %{public}dHz dpi=%{public}d", D.SW, D.SH, D.HZ, D.DPI);
    }
    bool r = D.started;
    pthread_mutex_unlock(&D.M);
    return r ? OK : FAIL;
}

#define DEV if (dev || !Ds[0].started) return BAD; Disp& D = Ds[0]; (void)D
#define LAY(i) if (!(i) || (i) > 64 || !D.L[i].used) return BAD; Layer& l = D.L[i]
struct Guard { Disp& D; explicit Guard(Disp& d) : D(d) { pthread_mutex_lock(&D.M); } ~Guard() { pthread_mutex_unlock(&D.M); } };

EXPORT int RegHotPlugCallback(hot_t cb, void* d) { if (start()) return FAIL; if (cb) cb(0, true, d); return OK; }
EXPORT int RegRefreshCallback(void*, void*) { return OK; }
EXPORT int RegHwcEventCallback(void*, void*) { return OK; }
EXPORT int RegSeamlessChangeCallback(void*, void*) { return OK; }
EXPORT int RegDisplayVBlankIdleCallback(void*, void*) { return OK; }
EXPORT int RegDisplayVBlankCallback(u32 dev, vblank_t cb, void* d) { DEV; pthread_mutex_lock(&VM); vb = cb; vbd = d; pthread_mutex_unlock(&VM); return OK; }
EXPORT int SetDisplayVsyncEnabled(u32 dev, bool on) { DEV; Guard g(D); D.vson = on; pthread_cond_broadcast(&D.CV); return OK; }
EXPORT int WaitForVBlank(u32 dev, u64* ns) { DEV; if (ns) *ns = now(); return OK; }
EXPORT int InitDisplay(u32 dev) { if (!dev && start()) return FAIL; DEV; return OK; }
EXPORT int DeinitDisplay(u32 dev) { DEV; return OK; }
EXPORT int GetDisplayCapability(u32 dev, Cap& c) { DEV; c.type = 1; c.phyw = (u32)(D.SW * 254 / (D.DPI * 10)); c.phyh = (u32)(D.SH * 254 / (D.DPI * 10)); c.layers = 12; c.virt = 0; c.wb = false; c.nprop = 0; return OK; }
EXPORT int GetDisplaySupportedModes(u32 dev, Vec<Mode>& v) { DEV; v.resize(1); v.b[0] = {D.SW, D.SH, (u32)D.HZ, 0}; return OK; }
EXPORT int GetDisplaySupportedModesExt(u32 dev, Vec<ModeExt>& v) { DEV; v.resize(1); v.b[0] = {D.SW, D.SH, (u32)D.HZ, 0, 0}; return OK; }
EXPORT int GetDisplayMode(u32 dev, u32& m) { DEV; m = 0; return OK; }
EXPORT int SetDisplayMode(u32 dev, u32 m) { DEV; return m ? BAD : OK; }
EXPORT int SetDisplayModeAsync(u32 dev, u32 m, mode_t_ cb, void* d) { DEV; if (m) return BAD; if (cb) cb(0, now(), d); return OK; }
EXPORT int GetDisplayVBlankPeriod(u32 dev, u64& p) { DEV; p = 1000000000ull / (u64)D.HZ; return OK; }
EXPORT int GetDisplayPowerStatus(u32 dev, u32& s) { DEV; s = D.power; return OK; }
EXPORT int SetDisplayPowerStatus(u32 dev, u32 s) { DEV; D.power = s; return OK; }
EXPORT int GetPanelPowerStatus(u32 dev, u32& s) { DEV; s = 0; return OK; }
EXPORT int GetDisplayBacklight(u32 dev, u32& v) { DEV; v = D.light; return OK; }
EXPORT int SetDisplayBacklight(u32 dev, u32 v) { DEV; D.light = v; return OK; }
EXPORT int GetDisplayProperty(u32 dev, u32, u64& v) { DEV; v = 0; return UNSUPPORTED; }
EXPORT int SetDisplayProperty(u32 dev, u32, u64) { DEV; return OK; }
EXPORT int GetDisplayConnectionType(u32 dev, u32& t) { DEV; t = 0; return OK; }
EXPORT int GetDisplaySupportedColorGamuts(u32 dev, Vec<int>& v) { DEV; v.resize(1); v.b[0] = 4; return OK; }
EXPORT int SetDisplayColorGamut(u32 dev, int) { DEV; return OK; }
struct HdrCap { u32 n; Vec<int> f; float most, average, least; };
struct Str { u8 b[24]; const char* c() const { return b[0] & 1 ? *(const char* const*)(b + 16) : (const char*)b + 1; } };
EXPORT int GetHDRCapabilityInfos(u32 dev, HdrCap& c) { DEV; c.f.resize(0); c.n = 0; c.most = 400; c.average = 200; c.least = 0; return OK; }
EXPORT int GetSupportedLayerPerFrameParameterKey(Vec<Str>& v) { v.resize(0); return OK; }
EXPORT int GetDisplayClientTargetProperty(u32 dev, int& fmt, int& space) { DEV; fmt = 12; space = 0; return OK; }
EXPORT int SetDisplayClientCrop(u32 dev, const Rect&) { DEV; return OK; }
EXPORT int SetDisplayClientDamage(u32 dev, const void*) { DEV; return OK; }
EXPORT int SetDisplayPerFrameParameter(u32, ...) { return OK; }
EXPORT int SetDisplayConstraint(u32, ...) { return OK; }
EXPORT int SetDisplayActiveRegion(u32, ...) { return OK; }

EXPORT int CreateLayer(u32 dev, const int* info, u32& id) {
    DEV; Guard g(D); (void)info;
    for (u32 i = 1; i <= 64; i++) if (!D.L[i].used) {
        memset(&D.L[i], 0, sizeof D.L[i]);
        D.L[i].used = true; D.L[i].fence = -1; D.L[i].type = DEVICE; D.L[i].alpha = 255; D.L[i].blend = 3;
        id = i; return OK;
    }
    return FAIL;
}
EXPORT int DestroyLayer(u32 dev, u32 i) { DEV; Guard g(D); LAY(i); if (l.fence >= 0) close(l.fence); l.used = false; l.fence = -1; return OK; }
EXPORT int SetLayerBuffer(u32 dev, u32 i, const BufferHandle& h, int fence) { DEV; Guard g(D); LAY(i); if (l.fence >= 0) close(l.fence); l.fence = fence; l.has = nb_from(&h, &l.nb); return OK; }
EXPORT int SetLayerCompositionType(u32 dev, u32 i, int t) { DEV; Guard g(D); LAY(i); l.type = t; return OK; }
EXPORT int SetLayerRegion(u32 dev, u32 i, const Rect& r) { DEV; Guard g(D); LAY(i); l.dst = r; return OK; }
EXPORT int SetLayerCrop(u32 dev, u32 i, const Rect& r) { DEV; Guard g(D); LAY(i); l.crop = r; return OK; }
EXPORT int SetLayerZorder(u32 dev, u32 i, u32 z) { DEV; Guard g(D); LAY(i); l.z = z; return OK; }
struct Alpha { bool global, pixel; u8 a0, a1, g; };
EXPORT int SetLayerAlpha(u32 dev, u32 i, const Alpha& a) { DEV; Guard g(D); LAY(i); l.alpha = a.global ? a.g : 255; return OK; }
EXPORT int SetLayerBlendType(u32 dev, u32 i, int b) { DEV; Guard g(D); LAY(i); l.blend = (u32)b; return OK; }
EXPORT int SetLayerColor(u32 dev, u32 i, const u32& c) { DEV; Guard g(D); LAY(i); memcpy(&l.color, &c, 4); return OK; }
EXPORT int SetLayerTransformMode(u32 dev, u32 i, int t) { DEV; Guard g(D); LAY(i); l.tr = t; return OK; }
#define ACCEPT(n) EXPORT int n(u32 dev, u32 i, ...) { DEV; Guard g(D); LAY(i); (void)l; return OK; }
ACCEPT(SetLayerVisibleRegion) ACCEPT(SetLayerDirtyRegion) ACCEPT(SetLayerMaskInfo) ACCEPT(SetLayerPreMulti) ACCEPT(SetLayerCompression) ACCEPT(SetLayerColorKey) ACCEPT(SetLayerPalette)
EXPORT int SetLayerPerFrameParameter(u32 dev, u32 i, const Str&, const Vec<u8>&) { DEV; Guard g(D); LAY(i); return OK; }
EXPORT int SetDisplayClientBuffer(u32 dev, const BufferHandle& h, int fence) { DEV; Guard g(D); if (D.fbfence >= 0) close(D.fbfence); D.fbfence = fence; D.hasfb = nb_from(&h, &D.fb); return OK; }

EXPORT int PrepareDisplayLayers(u32 dev, bool& flush) {
    DEV; Guard g(D);
    // Ask render_service to composite everything into client target (single RGBA framebuffer -> fastest & cleanest on SDL2!)
    D.nstack = 0; D.use_layer = false; D.shown = 0;
    for (u32 i = 1; i <= 64; i++) D.L[i].wanted_client = D.L[i].used && D.L[i].type != CLIENT;
    flush = true;
    return OK;
}
EXPORT int GetDisplayCompChange(u32 dev, Vec<u32>& ids, Vec<int>& types) {
    DEV; Guard g(D);
    u32 n = 0; for (u32 i = 1; i <= 64; i++) n += D.L[i].wanted_client;
    ids.resize(n); types.resize(n);
    n = 0; for (u32 i = 1; i <= 64; i++) if (D.L[i].wanted_client) { ids.b[n] = i; types.b[n++] = CLIENT; }
    return OK;
}
EXPORT int Commit(u32 dev, int& fence) {
    DEV; fence = -1;
    pthread_mutex_lock(&D.M);
    Frame f = {}; f.fence = -1;
    if (D.hasfb) { f.nb = D.fb; f.fence = D.fbfence; D.fbfence = -1; }
    else { pthread_mutex_unlock(&D.M); return OK; }
    while (D.qh - D.qt == 16) pthread_cond_wait(&D.CV, &D.M);
    f.seq = ++D.c->submits; D.Qf[D.qh++ & 15] = f;
    if (!D.frames++) LOG(4, "first frame %{public}ux%{public}u fmt=%{public}u stride=%{public}u", f.nb.w, f.nb.h, f.nb.fmt, f.nb.stride);
    pthread_cond_broadcast(&D.CV);
    fence = seq_fd(*D.c, f.seq);
    pthread_mutex_unlock(&D.M);
    return OK;
}
EXPORT int GetDisplayReleaseFence(u32 dev, Vec<u32>& ids, Vec<int>& fds) {
    DEV; pthread_mutex_lock(&D.M);
    u32 n = 0, k[64]; for (u32 i = 1; i <= 64; i++) if (D.L[i].used && D.L[i].has) k[n++] = i;
    ids.resize(n); fds.resize(n);
    for (u32 i = 0; i < n; i++) { ids.b[i] = k[i]; fds.b[i] = -1; }
    pthread_mutex_unlock(&D.M);
    return OK;
}

#define NOPE(n) EXPORT int n(...) { return UNSUPPORTED; }
NOPE(CreateVirtualDisplay) NOPE(DestroyVirtualDisplay) NOPE(SetVirtualDisplayBuffer) NOPE(FastPresent)
NOPE(GetDisplayIdentificationData) NOPE(GetDisplayVCPFeature) NOPE(SetDisplayVCPFeature)
NOPE(GetHardwareCursorStats) NOPE(EnableHardwareCursorStats) NOPE(UpdateHardwareCursor)
NOPE(SetTunnelLayerBuffer) NOPE(SetTunnelLayerId) NOPE(SetTunnelLayerPosition) NOPE(SetTunnelLayerProperty)
NOPE(CommitTunnelLayer) NOPE(SetDisplayOverlayResolution)
NOPE(GetLayerColor) NOPE(GetLayerAlpha) NOPE(GetLayerSize) NOPE(GetLayerColorKey)
NOPE(GetLayerPalette) NOPE(GetLayerCompression) NOPE(SetLayerReadback) NOPE(InvokeLayerCmd)
NOPE(GetDumpInfo) NOPE(UpdateConfig)
