// Syscall translation & virtualization for HarmonyOS x86_64 on Linux (ported from Droidmony/runtime/sys.cc).
#include "arena.h"

static const char* const realdev[] = {
    "null", "zero", "full", "random", "urandom", "tty", "ptmx", "fd", "stdin", "stdout", "stderr",
    "dri", "dri/renderD128", "dri/card0", "dri/card1", "dma_heap", "dma_heap/system", "dma_heap/system-uncached", 0
};
static char kroot[256]; static int kl;
static char broot[2][256]; static int bl[2], bs;

static void base_get() {
    char b[300]; memcpy(b, root, rootlen); memcpy(b + rootlen, "/../base", 9);
    i64 n = sc(N_readlinkat, -100, (u64)b, (u64)broot[0], 250);
    if (n > 0 && broot[0][0] == '/') {
        broot[0][n] = 0; bl[0] = (int)n;
        i64 f = sc(N_openat, -100, (u64)broot[0], 010000000 | 02000000, 0);
        if (f >= 0) {
            char p[40]; memcpy(p, "/proc/self/fd/", 14); char t[24]; int k = 0; char* w = p + 14; u64 v = (u64)f;
            do t[k++] = (char)('0' + v % 10); while (v /= 10);
            while (k) *w++ = t[--k]; *w = 0;
            n = sc(N_readlinkat, -100, (u64)p, (u64)broot[1], 255); sc(N_close, f);
            if (n > 0) { broot[1][n] = 0; bl[1] = (int)n; }
        }
    }
    __atomic_store_n(&bs, 1, __ATOMIC_RELEASE);
}

static void kroot_get() {
    i64 f = sc(N_openat, -100, (u64)root, 010000000 | 02000000, 0);
    if (f < 0) { kl = -1; return; }
    char n[40]; memcpy(n, "/proc/self/fd/", 14); char t[24]; int k = 0; char* w = n + 14; u64 v = (u64)f;
    do t[k++] = (char)('0' + v % 10); while (v /= 10);
    while (k) *w++ = t[--k]; *w = 0;
    i64 r = sc(N_readlinkat, -100, (u64)n, (u64)kroot, 255); sc(N_close, f);
    if (r > 0) kroot[r] = 0;
    __atomic_store_n(&kl, r > 0 ? (int)r : -1, __ATOMIC_RELEASE);
}

struct Path { char b[560]; const char* p; };
static bool digit(char c) { return c >= '0' && c <= '9'; }
static char* num(char* w, u64 v) { char t[24]; int k = 0; do t[k++] = (char)('0' + v % 10); while (v /= 10); while (k) *w++ = t[--k]; return w; }

static bool ours(i64 pid) {
    char b[40], l[256]; static char me[256]; static i64 ml;
    if (!ml) ml = sc(N_readlinkat, -100, (u64)"/proc/self/exe", (u64)me, 255);
    memcpy(b, "/proc/", 6); char* w = num(b + 6, (u64)pid); memcpy(w, "/exe", 5);
    i64 n = sc(N_readlinkat, -100, (u64)b, (u64)l, 255);
    return n == ml && n > 0 && !memcmp(l, me, (u64)n);
}
static i64 real_pid(i64 p) { return p == 1 && arena_have() && A->init_pid ? A->init_pid : p; }
static i64 seen_pid(i64 p) { return p > 1 && arena_have() && p == A->init_pid ? 1 : p; }
static bool may_kill(i64 p) { if (p > 0) return ours(p); if (p == -1) return false; i64 g = p ? -p : sc(N_getpgid, 0); return ours(g); }
static bool dotdot(const char* p) { for (; *p; p++) if (p[0] == '/' && ((p[1] == '.' && ((p[2] == '.' && (p[3] == '/' || !p[3])) || p[2] == '/' || !p[2])) || p[1] == '/')) return true; return false; }

struct Mnt { u32 t, s; u16 tl, sl; };
struct Ns { u32 n, used; u32 rl; char r[256]; Mnt m[512]; char x[88 << 10]; };
static Ns* ns;
static bool under(const char* g, const char* t, int l) { return !memcmp(g, t, (u64)l) && (!g[l] || g[l] == '/'); }
static int ns_path(const char* g, char* o, int cap) {
    int gl = (int)strlen(g);
    for (int i = (int)ns->n - 1; i >= 0; i--) {
        Mnt& m = ns->m[i]; if (gl < m.tl || !under(g, ns->x + m.t, m.tl)) continue;
        if (m.sl + gl - m.tl + 2 > cap) return -ENAMETOOLONG;
        memcpy(o, ns->x + m.s, m.sl); memcpy(o + m.sl, g + m.tl, (u64)(gl - m.tl + 1));
        if (!o[0]) { o[0] = '/'; o[1] = 0; }
        return 0;
    }
    if ((int)ns->rl + gl + 1 > cap) return -ENAMETOOLONG;
    memcpy(o, ns->r, ns->rl); memcpy(o + ns->rl, g, (u64)(gl + 1));
    return 0;
}
static i64 ns_cov(const char* p, i64 n, char* b) {
    char q[600], c[600]; if (!ns_path(p, q, 600) && eq(p, q)) { memcpy(b, p, (u64)n); return n; }
    int best = -1; i64 bn = -1;
    for (int i = (int)ns->n - 1; i >= 0; i--) {
        Mnt& m = ns->m[i]; if (m.sl > n || m.sl <= best || !under(p, ns->x + m.s, m.sl)) continue;
        i64 k = m.tl + n - m.sl; if (k > 500 || k > n + 40) continue;
        memcpy(c, ns->x + m.t, m.tl); memcpy(c + m.tl, p + m.sl, (u64)(n - m.sl + 1));
        if (ns_path(c, q, 600) || !eq(q, p)) continue;
        best = m.sl; memcpy(b, c, (u64)k); bn = k;
    }
    return bn;
}
static i64 ns_back(char* b, i64 n) {
    char p[512], o[512]; if (n <= 0 || n > 500) return n;
    memcpy(p, b, (u64)n); p[n] = 0;
    i64 r = ns_cov(p, n, b); if (r >= 0) return r;
    if (arena_have()) for (u32 k = 0; g_name(&A->gm, p, k, o, 500);) { i64 ol = (i64)strlen(o); if (ol <= n + 40 && (r = ns_cov(o, ol, b)) >= 0) return r; }
    if (ns->rl && n >= (i64)ns->rl && under(p, ns->r, (int)ns->rl)) { i64 bn = n - ns->rl; if (!bn) { b[0] = '/'; return 1; } memcpy(b, p + ns->rl, (u64)bn); return bn; }
    return n;
}
static Ns* ns_make() { if (!ns) { i64 m = sc(N_mmap, 0, sizeof(Ns), 3, 0x22, -1, 0); if (m < 0) return 0; ns = (Ns*)m; } return ns; }
static bool ns_add(const char* t, const char* sr) {
    if (!ns_make()) return false;
    int tl = (int)strlen(t), sl = (int)strlen(sr);
    if (ns->n == 512 || ns->used + tl + sl + 2 > sizeof ns->x) return false;
    Mnt& m = ns->m[ns->n]; m.t = ns->used; m.tl = (u16)tl; memcpy(ns->x + m.t, t, (u64)(tl + 1));
    m.s = m.t + (u32)tl + 1; m.sl = (u16)sl; memcpy(ns->x + m.s, sr, (u64)(sl + 1));
    ns->used += (u32)(tl + sl + 2); ns->n++;
    return true;
}
static char* ns_file(char* b, u32 pid) { memcpy(b, root, rootlen); memcpy(b + rootlen, "/../run/ns.", 11); *num(b + rootlen + 11, pid) = 0; return b; }
bool ns_save(u32 pid) { if (!ns) return false; char b[320]; i64 f = sc(N_openat, -100, (u64)ns_file(b, pid), 01101 | 02000000, 0600); if (f < 0) return false; bool ok = sc(N_write, f, (u64)ns, sizeof(Ns) - sizeof ns->x + ns->used) > 0; sc(N_close, f); return ok; }
void ns_load(u32 pid) { char b[320]; i64 f = sc(N_openat, -100, (u64)ns_file(b, pid), 02000000); if (f < 0) return; if (ns_make()) sc(N_read, f, (u64)ns, sizeof(Ns)); sc(N_close, f); sc(N_unlinkat, -100, (u64)b, 0); }
static bool have_gm() { return arena_have() && A->gm.n; }

static int tr(const char* g, Path& o, bool wr = false) {
    o.p = g; if (!g || g[0] != '/') return 0;
    char n[520];
    if (dotdot(g)) {
        int k = 0; const char* s = g;
        while (*s) {
            while (*s == '/') s++;
            const char* e = s; while (*e && *e != '/') e++;
            int l = (int)(e - s);
            if (l == 2 && s[0] == '.' && s[1] == '.') { while (k && n[--k] != '/'); }
            else if (l && !(l == 1 && *s == '.')) { if (k + l + 2 >= 520) return -ENAMETOOLONG; n[k++] = '/'; memcpy(n + k, s, (u64)l); k += l; }
            s = e;
        }
        if (!k) n[k++] = '/'; n[k] = 0; g = n;
    }
    while (g[0] == '/' && g[1] == '/') g++;
    char nb[560];
    if (ns && !((pre(g, root) && (!g[rootlen] || g[rootlen] == '/')) || (kl > 0 && pre(g, kroot) && (!g[kl] || g[kl] == '/')))) {
        if (int e = ns_path(g, nb, 560)) return e;
        g = nb;
    }
    char gb[560]; if (have_gm() && g_map(&A->gm, g, gb, 560)) g = gb;
    bool real = false;
    if (pre(g, "/proc") && (!g[5] || g[5] == '/')) real = true;
    else if (pre(g, "/dev/")) { for (int i = 0; realdev[i]; i++) if (eq(g + 5, realdev[i])) real = true; if (pre(g + 5, "pts") && (!g[8] || g[8] == '/')) real = true; }
    else if (pre(g, "/sys/devices/system/cpu")) real = true;
    else if ((pre(g, root) && (!g[rootlen] || g[rootlen] == '/')) || (kl > 0 && pre(g, kroot) && (!g[kl] || g[kl] == '/'))) real = true;
    if (real && g[1] == 'p' && g[5] == '/') {
        if (g[6] == '1' && (g[7] == '/' || !g[7]) && arena_have() && A->init_pid) {
            memcpy(o.b, "/proc/", 6); char* w = num(o.b + 6, A->init_pid);
            if (strlen(g) > 400) return -ENAMETOOLONG;
            memcpy(w, g + 7, strlen(g + 7) + 1); o.p = o.b; return 0;
        }
        if (g[6] && !digit(g[6]) && !pre(g + 6, "self") && !pre(g + 6, "thread-self")) {
            if (strlen(g) + rootlen + 8 > 560) return -ENAMETOOLONG;
            memcpy(o.b, root, rootlen); memcpy(o.b + rootlen, "/.fake", 6); memcpy(o.b + rootlen + 6, g, strlen(g) + 1);
            if (wr || !sc(N_faccessat, -100, (u64)o.b, 0)) { o.p = o.b; return 0; }
        }
    }
    int l = (int)strlen(g), r = real ? 0 : rootlen;
    if (l + r + 1 > 560) return -ENAMETOOLONG;
    memcpy(o.b, root, r); memcpy(o.b + r, g, (u64)(l + 1)); o.p = o.b;
    return 0;
}

static i64 strip(char* b, i64 n, const char* r, int l) {
    if (l <= 0 || n < l || memcmp(b, r, (u64)l) || (n > l && b[l] != '/')) return -1;
    if (n == l) { b[0] = '/'; return 1; }
    n -= l; for (i64 i = 0; i < n; i++) { b[i] = b[i + l]; asm volatile(""); } return n;
}
static i64 back(char* b, i64 n) {
    if (!__atomic_load_n(&kl, __ATOMIC_ACQUIRE)) kroot_get();
    if (!__atomic_load_n(&bs, __ATOMIC_ACQUIRE)) base_get();
    i64 r = strip(b, n, kroot, kl); if (r < 0) r = strip(b, n, root, rootlen);
    for (int i = 0; i < 2 && r < 0; i++) r = strip(b, n, broot[i], bl[i]);
    if (r < 0) return n;
    return ns ? ns_back(b, r) : r;
}
static bool lent(u64 dir, const char* p) {
    if (!p || pre(p, "/proc/")) return false;
    if (!__atomic_load_n(&bs, __ATOMIC_ACQUIRE)) base_get();
    if (bl[0] <= 0) return false;
    char b[300]; i64 n = sc(N_readlinkat, dir, (u64)p, (u64)b, 299);
    if (n < bl[0]) return false; b[n] = 0;
    return pre(b, broot[0]) && (!b[bl[0]] || b[bl[0]] == '/');
}
static bool clean(const char* g, char* o) {
    int k = 0; if (!g || g[0] != '/') return false;
    for (; *g; g++) { if (*g == '/' && (g[1] == '/' || (!g[1] && k))) continue; if (k > 500) return false; o[k++] = *g; }
    if (!k) o[k++] = '/'; o[k] = 0; return !dotdot(o);
}
static void lock_mounts() { for (int i = 0; __atomic_exchange_n(&A->gm_l, 1, __ATOMIC_ACQUIRE) && i < 2000; i++) sc(N_sched_yield); }
static bool keeper() { extern const char* prog; int l = (int)strlen(prog); return arena_have() && l > 15 && eq(prog + l - 15, "/storage_daemon"); }
static i64 g_mount(const char* src, const char* dst, const char* type, u64 fl, const char* opt) {
    bool hm = type && eq(type, "hmdfs"), share = type && eq(type, "sharefs");
    if ((!(fl & 0x1000) && !share && !hm) || fl & 0x20) return 0;
    char s[512], d[512], w[512]; if (!clean(src, s) || !clean(dst, d)) return -EINVAL;
    Path a, b; if (tr(s, a) || tr(d, b) || sc(N_faccessat, -100, (u64)a.p, 0) || sc(N_faccessat, -100, (u64)b.p, 0)) return -ENOENT;
    static const char* const view[] = {"/device_view", "/device_view/local", "/device_view/cloud", "/merge_view", "/cloud_merge_view", 0};
    bool ok = true; lock_mounts();
    if (!hm) ok = g_add(&A->gm, d, s);
    else if (g_opt(opt, "cloud_disk", w, 512)) ok = g_opt(opt, "cache_dir", w, 512) && g_add(&A->gm, d, w);
    else for (int i = 0; view[i] && ok; i++) { int l = (int)strlen(d); if (l > 400) break; memcpy(w, d, l); memcpy(w + l, view[i], strlen(view[i]) + 1); Path p; if (tr(w, p)) { ok = false; break; } sc(N_mkdirat, -100, (u64)p.p, 0771); if (i != 0 && i != 2) ok = g_add(&A->gm, w, s); }
    __atomic_store_n(&A->gm_l, 0, __ATOMIC_RELEASE);
    return ok ? 0 : -ENOMEM;
}
static i64 mount(const char* src, const char* dst, const char* type, u64 fl) {
    if (!arena_have() || mypid() == A->init_pid) return 0;
    bool share = type && eq(type, "sharefs"); if ((!(fl & 0x1000) && !share) || fl & 0x20) return 0;
    char s[512], d[512], q[600]; if (!clean(src, s) || !clean(dst, d)) return 0;
    Path a, b; if (tr(s, a) || tr(d, b)) return -ENOENT;
    if (sc(N_faccessat, -100, (u64)a.p, 0) || sc(N_faccessat, -100, (u64)b.p, 0)) return -ENOENT;
    if (!ns && eq(s, d)) return 0;
    if (ns) { if (int e = ns_path(s, q, 600)) return e; char w[600]; if (!ns_path(d, w, 600) && eq(w, q)) return 0; }
    else memcpy(q, s, strlen(s) + 1);
    return ns_add(d, q) ? 0 : -ENOMEM;
}
static i64 umount(const char* dst) { char d[512]; if (!ns || !clean(dst, d)) return 0; for (int i = (int)ns->n - 1; i >= 0; i--) if (eq(ns->x + ns->m[i].t, d)) { for (u32 k = (u32)i; k + 1 < ns->n; k++) { ns->m[k] = ns->m[k + 1]; asm volatile(""); } ns->n--; break; } return 0; }
static i64 pivot(const char* nr) {
    char d[256], q[600]; if (!arena_have() || mypid() == A->init_pid || !nr || strlen(nr) > 200 || !clean(nr, d) || !ns_make()) return 0;
    if (eq(d, "/")) return 0; if (int e = ns_path(d, q, 600)) return e;
    int l = (int)strlen(d); if (strlen(q) > 250) return -ENAMETOOLONG;
    u32 k = 0; for (u32 i = 0; i < ns->n; i++) { Mnt m = ns->m[i]; if (m.tl <= l || !under(ns->x + m.t, d, l)) continue; m.t += (u32)l; m.tl -= (u16)l; ns->m[k++] = m; }
    ns->n = k; ns->rl = (u32)strlen(q); memcpy(ns->r, q, ns->rl + 1); return 0;
}

static u32 myuid = ~0u;
static u32 real_uid() { if (myuid == ~0u) myuid = (u32)sc(N_getuid); return myuid; }
static const char OWNER[] = "user.droidmony.owner";
struct Of {
    int fd; const char* p; char b[600];
    Of(u64 dir, const char* q) : fd(-1), p(q) {
        if (!q || !*q) { fd = (int)dir; p = 0; }
        else if (*q != '/' && (int)dir != -100) {
            char t[12]; int k = 0, n = (int)strlen(q); if (n > 560) { p = 0; return; }
            memcpy(b, "/proc/self/fd/", 14); char* w = b + 14; u32 v = (u32)dir;
            do t[k++] = (char)('0' + v % 10); while (v /= 10); while (k) *w++ = t[--k]; *w++ = '/'; memcpy(w, q, (u64)(n + 1)); p = b;
        }
    }
};
static bool owner(const Of& o, u32* v) { return (o.p ? sc(N_getxattr, (u64)o.p, (u64)OWNER, (u64)v, 8) : o.fd >= 0 ? sc(N_fgetxattr, o.fd, (u64)OWNER, (u64)v, 8) : -1) == 8; }
static void give(const Of& o, u64 st, u32 uid, u32 gid) {
    KStat* s = (KStat*)st; if ((s->mode & 0170000) != 0040000 || s->uid != real_uid()) return;
    u32 v[2] = {0, 0}; bool had = owner(o, v);
    u32 w[2] = {uid == ~0u ? v[0] : uid, gid == ~0u ? v[1] : gid};
    if (w[0] == v[0] && w[1] == v[1] && (had || !(w[0] | w[1]))) return;
    o.p ? sc(N_setxattr, (u64)o.p, (u64)OWNER, (u64)w, 8, 0) : sc(N_fsetxattr, o.fd, (u64)OWNER, (u64)w, 8, 0);
}
static i64 own(i64 r, u64 st, const Of& o) {
    if (r == 0 && st) {
        KStat* s = (KStat*)st;
        if ((s->mode & 0171000) == 0011000) { s->rdev = (13 << 8) | (64 + (s->mode & 7)); s->mode = 020660; }
        if (s->uid == real_uid()) { u32 v[2]; const bool k = (s->mode & 0170000) == 0040000 && owner(o, v); s->uid = k ? v[0] : 0; s->gid = k ? v[1] : 0; }
    }
    return r;
}

struct Sun { u16 fam; char p[108]; };
static u64 inst() { return arena_have() ? A->magic : 0; }
static i64 sun(u64 ad, u64& len, Sun& o, char* path) {
    path[0] = 0; const Sun* s = (const Sun*)ad; if (!ad || len < 3 || s->fam != 1 || s->p[0] != '/') return (i64)ad;
    int n = 0; while (n < (int)len - 2 && n < 108 && s->p[n]) { path[n] = s->p[n]; n++; } path[n] = 0;
    if (eq(path, "/dev/unix/socket/mshdisp")) {
        static const char hp[] = "/tmp/msh-x86-disp.sock";
        o.fam = 1; memcpy(o.p, hp, sizeof hp); len = 2 + sizeof hp; path[0] = 0; return (i64)&o;
    }
    if (eq(path, "/dev/unix/socket/virgl")) {
        static const char hp[] = "/tmp/msh-x86-virgl.sock";
        o.fam = 1; memcpy(o.p, hp, sizeof hp); len = 2 + sizeof hp; path[0] = 0; return (i64)&o;
    }
    o.fam = 1; char* w = o.p; *w++ = 0; *w++ = 'm'; u64 m = inst();
    for (int i = 0; i < 8; i++) *w++ = "0123456789abcdef"[m >> (60 - 4 * i) & 15];
    int k = n;
    if (k > 96) { u64 h = 14695981039346656037ul; for (int i = 0; i < n; i++) h = (h ^ (u8)path[i]) * 1099511628211ul; k = 80; memcpy(w + 80, "#", 1); for (int i = 0; i < 15; i++) w[81 + i] = "0123456789abcdef"[h >> (60 - 4 * i) & 15]; memcpy(w, path, 80); w += 96; }
    else { memcpy(w, path, (u64)k); w += k; }
    len = (u64)(w - (char*)&o); return (i64)&o;
}
static i64 with_sun(long nr, u64* x, int ai, int li) {
    Sun o; char g[110]; u64 len = x[li]; i64 a = sun(x[ai], len, o, g);
    u64 y[6]; for (int i = 0; i < 6; i++) y[i] = x[i]; y[ai] = (u64)a; y[li] = len;
    if (nr == N_bind && g[0]) { Path p; if (int e = tr(g, p)) return e; i64 f = sc(N_openat, -100, (u64)p.p, 0101 | 0200 | 02000000, 0666); if (f == -EEXIST) return -98; if (f < 0) return f; sc(N_close, f); }
    return sc(nr, y[0], y[1], y[2], y[3], y[4], y[5]);
}
static void unsun(u64 ad, u32* l) {
    Sun* s = (Sun*)ad; if (!ad || *l < 11 || s->fam != 1 || s->p[0] || s->p[1] != 'm' || s->p[10] != '/') return;
    int n = (int)*l - 12; for (int i = 0; i < n; i++) { s->p[i] = s->p[i + 10]; asm volatile(""); } s->p[n] = 0; *l = (u32)(n + 3);
}

bool net_socket(u64* x, i64& r), net_send(u64* x, i64& r), net_sendmsg(u64* x, i64& r), net_bind(u64* x, bool conn, i64& r), net_opt(u64* x, i64& r), net_ioctl(u32 cmd, u64 arg, i64& r);
i64 net_bpf(int cmd, u32* a, u64 size); void net_name(u64 a, u32* l, bool self);
void arena_exec(); i64 dev_open(const char* g, int flags); bool dev_ioctl(u64 fd, u32 cmd, u64 arg, i64& r); bool dev_yes(u64 fd);

static i64 do_exec(const char* g, char** av, char** ev) {
    Path p; int e = tr(g, p); if (e) return e;
    if (eq(g, "/proc/self/exe")) return -ENOENT;
    i64 fd = sc(N_openat, -100, (u64)p.p, 02000000); if (fd < 0) return fd;
    char h[128]; i64 n = sc(N_pread64, fd, (u64)h, 127, 0);
    KStat st; i64 q = sc(N_fstat, fd, (u64)&st); sc(N_close, fd);
    if (q < 0 || !(st.mode & 0111)) return -13;
    if (n < 4) return -8; h[n] = 0;
    static char exe[256]; if (!exe[0]) { i64 k = sc(N_readlinkat, -100, (u64)"/proc/self/exe", (u64)exe, 255); if (k <= 0) return -ENOENT; }
    char rt[260]; rt[0] = '+'; int t = 1; if (trace) rt[t++] = '!'; memcpy(rt + t, root, rootlen + 1);
    int ac = 0; while (av && av[ac]) ac++;
    const char** v = (const char**)__builtin_alloca((u64)(ac + 8) * 8);
    int k = 0; v[k++] = "msh"; v[k++] = rt; char in[128];
    if (h[0] == '#' && h[1] == '!') {
        int i = 2; while (h[i] == ' ') i++; int s = i; while (h[i] && h[i] != '\n' && h[i] != ' ') i++;
        bool more = h[i] == ' '; h[i] = 0; memcpy(in, h + s, (u64)(i - s + 1)); v[k++] = in; v[k++] = in;
        if (more) { i++; while (h[i] == ' ') i++; int a = i; while (h[i] && h[i] != '\n') i++; h[i] = 0; if (h[a]) v[k++] = h + a; }
        v[k++] = g; for (int j = 1; j < ac; j++) v[k++] = av[j];
    } else {
        if (*(u32*)h != 0x464c457f) return -8;
        v[k++] = g; v[k++] = ac ? av[0] : g; for (int j = 1; j < ac; j++) v[k++] = av[j];
    }
    v[k] = 0;
    ctx_pending(); arena_exec();
    return sc(N_execve, (u64)exe, (u64)v, (u64)ev);
}

static i64 setid_(long nr, u64* x) {
    auto one = [](u32& d, u64 v) { if ((u32)v != ~0u) d = (u32)v; };
    switch (nr) {
        case N_setuid: ids.r = ids.e = ids.s = (u32)x[0]; break;
        case N_setgid: ids.gr = ids.ge = ids.gs = (u32)x[0]; break;
        case N_setreuid: one(ids.r, x[0]); one(ids.e, x[1]); ids.s = ids.e; break;
        case N_setregid: one(ids.gr, x[0]); one(ids.ge, x[1]); ids.gs = ids.ge; break;
        case N_setresuid: one(ids.r, x[0]); one(ids.e, x[1]); one(ids.s, x[2]); break;
        case N_setresgid: one(ids.gr, x[0]); one(ids.ge, x[1]); one(ids.gs, x[2]); break;
    }
    return 0;
}
static bool runs(const char* w) { extern const char* prog; int n = (int)strlen(prog), l = (int)strlen(w); return n >= l && eq(prog + n - l, w); }
static i64 rank(u64 which, u64 who, i32 v) { if (v < -15 && !runs("/hdf_devhost")) v = ids.e >= 10000 ? -10 : -5; return sc(N_setpriority, which, who, (u64)(i64)v); }
static i64 real_time(u64 tid, u32 how, i64 r) { how &= 0xff; if (r == -EPERM && (how == 1 || how == 2) && runs("/hdf_devhost")) sc(N_setpriority, 0, tid, (u64)(i64)-15); return r == -EPERM || r == -13 ? 0 : r; }
static i64 setid(long nr, u64* x) { const bool was = ids.e >= 10000; i64 r = setid_(nr, x); if (!was && ids.e >= 10000 && sc(N_getpriority, 0, 0) > 20) sc(N_setpriority, 0, 0, 0); task_note(); return r; }
struct Ucred { u32 pid, uid, gid; };
static void fix_cred(Ucred* c) { if (Task* t = task_find(c->pid)) { c->uid = t->uid; c->gid = t->gid; } c->pid = (u32)seen_pid(c->pid); }

static i64 label(long nr, u64 f, u64* x) {
    const char* n = (const char*)x[1];
    bool se = eq(n, "security.selinux"), done = eq(n, "security.sehash");
    static const char un[] = "user.msh.selinux", no[] = "u:object_r:unlabeled:s0";
    bool is_set = (nr == N_setxattr || nr == N_lsetxattr || nr == N_fsetxattr);
    if (done) return sc(nr, f, (u64)"user.msh.sehash", x[2], x[3], x[4]);
    if (is_set) { if (se && x[3] < 200) sc(nr, f, (u64)un, x[2], x[3], 0); return 0; }
    if (!se) return sc(nr, f, (u64)n, x[2], x[3]);
    i64 r = sc(nr, f, (u64)un, x[2], x[3]);
    if (r > 0 || r == -34 || r == -ENOENT || r == -EBADF) return r;
    if (!x[3]) return sizeof no;
    if (x[3] < sizeof no) return -34;
    memcpy((void*)x[2], no, sizeof no); return sizeof no;
}

static const char* const gf[] = {
    "cgroup.procs", "tasks", "memory.app_score", "memory.name", "memory.zswapd_single_memcg_param",
    "memory.force_shrink_anon", "memory.force_shrink_all", "memory.force_shrink_anon_bycount",
    "memory.force_shrink_purgeable_bysize", "memory.force_swapin", "memory.force_swapout", "memory.stat",
    "memory.swap_full_ratio", "memory.ub_ufs2zram_ratio", "memory.zram_wm_ratio", "memory.pre_decompress_enable",
    "memory.soft_limit_in_bytes", "memory.max", "memory.high", "memory.oom_control", "memory.usage_in_bytes",
    "memory.limit_in_bytes", "memory.anon_refault", "memory.ledger_limit", "memory.ledger_stat",
    "cgroup.event_control", "memory.pressure_level", "memory.avail_buffers", "memory.avail_lru_anon_wmark",
    "memory.eswap_info", "memory.force_soft_limit_reclaim", "memory.gpu_reclaimed", "memory.ledger_pressure",
    "memory.psi_health_info", "memory.psi_report_dynamic_param", "memory.reclaim_wmark_swap",
    "memory.soft_limit_param", "memory.space_info", "memory.total_info_per_app", "memory.zswapd_adaptive_enable",
    "memory.zswapd_pressure", "memory.zswapd_presure_show"
};
static i64 group(long nr, const char* p, u64 fl, i64 r) {
    int l = (int)strlen(p);
    if (l > 400 || (nr == N_mkdirat ? (r && r != -17) || !pre(p + rootlen, "/dev/memcg") : !(fl & 0x200) || r != -39)) return r;
    char b[480]; memcpy(b, p, l); b[l++] = '/'; int n = 0;
    for (const char* f : gf) {
        if (nr == N_mkdirat && n++ == 25 && p[rootlen + 10] && p[rootlen + 11]) break;
        memcpy(b + l, f, strlen(f) + 1);
        if (nr == N_mkdirat) { i64 d = sc(N_openat, -100, (u64)b, 0101 | 02000000, 0666); if (d >= 0) sc(N_close, d); }
        else sc(N_unlinkat, -100, (u64)b, 0);
    }
    return nr == N_mkdirat ? r : sc(N_unlinkat, -100, (u64)p, fl);
}

static bool passcred;
#define P(n) Path p##n; if (int e = tr((const char*)x[n], p##n)) return e

void lone_page() {}
static i64 go(u64* x);

static bool from_cwd(u64* x, i64& r) {
    long nr = (long)x[8]; int i;
    if (!ns || !ns->rl) return false;
    switch (nr) {
        case N_statfs: case N_truncate: case N_chdir: case N_open: case N_stat: case N_lstat:
        case N_access: case N_mkdir: case N_rmdir: case N_unlink: case N_chmod: case N_chown:
        case N_lchown: case N_readlink: case N_mknod: case N_creat:
            i = 0; break;
        case N_mknodat: case N_mkdirat: case N_unlinkat: case N_faccessat: case N_fchmodat:
        case N_openat: case N_readlinkat: case N_newfstatat: case N_utimensat: case N_statx:
        case N_openat2: case N_faccessat2: case N_fchmodat2:
            i = 1; if ((int)x[0] != -100) return false; break;
        default: return false;
    }
    const char* g = (const char*)x[i]; if (!g || !g[0] || g[0] == '/') return false;
    char c[1100]; i64 n = sc(N_getcwd, (u64)c, 500); if (n <= 1 || c[0] != '/') return false;
    n = back(c, n - 1); int l = (int)strlen(g); if (n + l + 2 > (i64)sizeof c || l > 500) return false;
    if (c[n - 1] != '/') c[n++] = '/'; memcpy(c + n, g, (u64)(l + 1));
    u64 y[9]; for (int k = 0; k < 9; k++) y[k] = x[k]; y[i] = (u64)c; r = go(y); return true;
}

static bool profile_path(const char* g) { return pre(g, "/data/service/el1/public/profiles") && (!g[33] || g[33] == '/'); }
static bool fd_is_profile(u64 fd, const char* rel = 0) {
    char l[48], g[512]; memcpy(l, "/proc/self/fd/", 14); *num(l + 14, fd) = 0;
    i64 n = sc(N_readlinkat, -100, (u64)l, (u64)g, 500); if (n <= 0) return false;
    g[n] = 0; n = back(g, n); g[n] = 0;
    if (rel && rel[0]) { if (g[n - 1] != '/') g[n++] = '/'; int rl = (int)strlen(rel); if (n + rl >= 512) return false; memcpy(g + n, rel, (u64)(rl + 1)); }
    return profile_path(g);
}
static bool is_profile_target(i64 dirfd, const char* p, const char* orig) {
    if (pre(p, root)) return profile_path(p + rootlen);
    return dirfd >= 0 && orig && orig[0] != '/' && fd_is_profile((u64)dirfd, orig);
}
static u64 profile_mode(i64 dirfd, const char* p, const char* orig, u64 m, bool must_be_dir) {
    if ((m & 0700) == 0700 || !is_profile_target(dirfd, p, orig)) return m;
    if (must_be_dir) { KStat sb; if (sc(N_newfstatat, dirfd, (u64)p, (u64)&sb, 0x100) || (sb.mode & 0170000) != 0040000) return m; }
    return m | 0700;
}
static bool shares_data(const char* dir) {
    Path data; KStat a, b;
    return !tr("/data", data) && !sc(N_newfstatat, -100, (u64)dir, (u64)&a, 0) && !sc(N_newfstatat, -100, (u64)data.p, (u64)&b, 0) && a.dev == b.dev;
}

static i64 go(u64* x) {
    long nr = (long)x[8];
    if (i64 r; from_cwd(x, r)) return r;

    // Legacy x86_64 path syscalls -> forward into *at equivalents cleanly
    switch (nr) {
        case N_open: { u64 y[9] = {(u64)-100, x[0], x[1], x[2], 0, 0, 0, 0, N_openat}; return go(y); }
        case N_creat: { u64 y[9] = {(u64)-100, x[0], 0101 | 01000, x[1], 0, 0, 0, 0, N_openat}; return go(y); }
        case N_stat: { u64 y[9] = {(u64)-100, x[0], x[1], 0, 0, 0, 0, 0, N_newfstatat}; return go(y); }
        case N_lstat: { u64 y[9] = {(u64)-100, x[0], x[1], 0x100, 0, 0, 0, 0, N_newfstatat}; return go(y); }
        case N_access: { u64 y[9] = {(u64)-100, x[0], x[1], 0, 0, 0, 0, 0, N_faccessat}; return go(y); }
        case N_mkdir: { u64 y[9] = {(u64)-100, x[0], x[1], 0, 0, 0, 0, 0, N_mkdirat}; return go(y); }
        case N_rmdir: { u64 y[9] = {(u64)-100, x[0], 0x200, 0, 0, 0, 0, 0, N_unlinkat}; return go(y); }
        case N_unlink: { u64 y[9] = {(u64)-100, x[0], 0, 0, 0, 0, 0, 0, N_unlinkat}; return go(y); }
        case N_rename: { u64 y[9] = {(u64)-100, x[0], (u64)-100, x[1], 0, 0, 0, 0, N_renameat}; return go(y); }
        case N_link: { u64 y[9] = {(u64)-100, x[0], (u64)-100, x[1], 0, 0, 0, 0, N_linkat}; return go(y); }
        case N_symlink: { u64 y[9] = {x[0], (u64)-100, x[1], 0, 0, 0, 0, 0, N_symlinkat}; return go(y); }
        case N_readlink: { u64 y[9] = {(u64)-100, x[0], x[1], x[2], 0, 0, 0, 0, N_readlinkat}; return go(y); }
        case N_chmod: { u64 y[9] = {(u64)-100, x[0], x[1], 0, 0, 0, 0, 0, N_fchmodat}; return go(y); }
        case N_chown: { u64 y[9] = {(u64)-100, x[0], x[1], x[2], 0, 0, 0, 0, N_fchownat}; return go(y); }
        case N_lchown: { u64 y[9] = {(u64)-100, x[0], x[1], x[2], 0x100, 0, 0, 0, N_fchownat}; return go(y); }
        case N_mknod: { u64 y[9] = {(u64)-100, x[0], x[1], x[2], 0, 0, 0, 0, N_mknodat}; return go(y); }
        case N_utime: case N_utimes: { P(0); return sc(nr, (u64)p0.p, x[1]); }
        case N_futimesat: { P(1); return sc(nr, x[0], (u64)p1.p, x[2]); }
    }

    switch (nr) {
        case N_setxattr: case N_lsetxattr: case N_getxattr: case N_lgetxattr:
        case N_listxattr: case N_llistxattr: case N_removexattr: case N_lremovexattr: {
            P(0);
            if (x[1] && pre((const char*)x[1], "security.")) return label(nr, (u64)p0.p, x);
            return sc(nr, (u64)p0.p, x[1], x[2], x[3], x[4]);
        }
        case N_fsetxattr: case N_fgetxattr:
            return x[1] && pre((const char*)x[1], "security.") ? label(nr, x[0], x) : sc(nr, x[0], x[1], x[2], x[3], x[4]);
        case N_getcwd: { i64 r = sc(N_getcwd, x[0], x[1]); if (r <= 0) return r; r = back((char*)x[0], r - 1); ((char*)x[0])[r] = 0; return r + 1; }
        case N_ioctl: { i64 r; if (net_ioctl((u32)x[1], x[2], r)) return r; if (dev_ioctl(x[0], (u32)x[1], x[2], r)) return r; r = sc(N_ioctl, x[0], x[1], x[2]); return (r == -25 || r == -13) && dev_yes(x[0]) ? 0 : r; }
        case N_inotify_add_watch: { P(1); return sc(N_inotify_add_watch, x[0], (u64)p1.p, x[2]); }
        case N_mknodat: { P(1); i64 r = sc(N_mknodat, x[0], (u64)p1.p, x[2], x[3]); const u64 k = (x[2] >> 12) & 15; if ((r != -13 && r != -1) || (k != 1 && k != 12)) return r; i64 f = sc(N_openat, x[0], (u64)p1.p, 0301 | 02000000, 0600); if (f >= 0) sc(N_close, f); return f < 0 ? f : 0; }
        case N_fchmodat: case N_fchmodat2: { Path p1; if (int e = tr((const char*)x[1], p1, true)) return e; u64 m = profile_mode((i64)x[0], p1.p, (const char*)x[1], x[2], true); return sc(nr, x[0], (u64)p1.p, m, x[3]); }
        case N_mkdirat: case N_unlinkat: { P(1); u64 m = nr == N_mkdirat ? profile_mode((i64)x[0], p1.p, (const char*)x[1], x[2], false) : x[2]; i64 r = sc(nr, x[0], (u64)p1.p, m); return pre(p1.p, root) && pre(p1.p + rootlen, "/dev/") ? group(nr, p1.p, m, r) : r; }
        case N_faccessat: { P(1); return sc(N_faccessat, x[0], (u64)p1.p, x[2]); }
        case N_faccessat2: { P(1); i64 r = sc(nr, x[0], (u64)p1.p, x[2], x[3]); if (r != -ENOSYS || (x[2] & ~7ul) || (x[3] & ~0x1300ul)) return r; if (x[3] & 0x1000 && p1.p && !p1.p[0]) return r; if (x[3] & 0x100) { KStat sb; if (i64 e = sc(N_newfstatat, x[0], (u64)p1.p, (u64)&sb, 0x100)) return e; if (!x[2] || (sb.mode & 0170000) == 0120000) return 0; } return sc(N_faccessat, x[0], (u64)p1.p, x[2]); }
        case N_timerfd_create: { u64 c = x[0]; if (c == 8 || c > 11) c = 0; else if (c == 9) c = 7; return sc(N_timerfd_create, c, x[1]); }
        case N_utimensat: case N_statx: { P(1); i64 r = sc(nr, x[0], (u64)p1.p, x[2], x[3], x[4]); if (nr == N_statx && !r && (x[2] & 0x100) && (((u16*)x[4])[14] & 0170000) == 0120000 && lent(x[0], p1.p)) r = sc(nr, x[0], (u64)p1.p, x[2] & ~0x100ul, x[3], x[4]); if (nr == N_statx && !r) ((u64*)x[4])[7] |= 0x100000; return r; }
        case N_fchownat: { P(1); i64 r = sc(N_faccessat, x[0], (u64)p1.p, 0); KStat sb; if (!r && !sc(N_newfstatat, x[0], (u64)p1.p, (u64)&sb, x[4] & 0x1100)) give(Of(x[0], p1.p), (u64)&sb, (u32)x[2], (u32)x[3]); return r; }
        case N_fchown: { KStat sb; if (!sc(N_fstat, x[0], (u64)&sb)) give(Of(x[0], 0), (u64)&sb, (u32)x[1], (u32)x[2]); return 0; }
        case N_fchmod: { u64 m = x[1]; if ((m & 0700) != 0700) { KStat sb; if (!sc(N_fstat, x[0], (u64)&sb) && (sb.mode & 0170000) == 0040000 && fd_is_profile(x[0])) m |= 0700; } return sc(N_fchmod, x[0], m); }
        case N_symlinkat: { P(0); P(2); return sc(N_symlinkat, (u64)p0.p, x[1], (u64)p2.p); }
        case N_linkat: case N_renameat: case N_renameat2: { P(1); P(3); return sc(nr, x[0], (u64)p1.p, x[2], (u64)p3.p, x[4]); }
        case N_umount2: if (keeper()) { char d[512]; if (clean((char*)x[0], d)) { lock_mounts(); g_del(&A->gm, d); __atomic_store_n(&A->gm_l, 0, __ATOMIC_RELEASE); } return 0; } return umount((char*)x[0]);
        case N_mount: return keeper() ? g_mount((char*)x[0], (char*)x[1], (char*)x[2], x[3], (char*)x[4]) : mount((char*)x[0], (char*)x[1], (char*)x[2], x[3]);
        case N_pivot_root: return pivot((char*)x[0]);
        case N_chroot: case N_unshare: case N_setns: case N_sethostname: case N_setdomainname: return 0;
        case N_statfs: {
            if (x[0] && eq((char*)x[0], "/sys/fs/selinux") && arena_have()) { memset((void*)x[1], 0, 120); *(u64*)x[1] = 0xf97cff8c; ((u64*)x[1])[1] = 4096; return 0; }
            P(0); i64 r = sc(nr, (u64)p0.p, x[1]);
            extern bool storage_manager;
            if (!r && storage_manager && eq((const char*)x[0], "/") && shares_data(p0.p)) { struct Fs { u64 type, bsize, blocks, bfree, bavail; }; Fs* fs = (Fs*)x[1]; fs->blocks = fs->bfree = fs->bavail = 0; }
            return r;
        }
        case N_truncate: case N_chdir: { P(0); return sc(nr, (u64)p0.p, x[1]); }
        case N_accept: return sc(N_accept4, x[0], x[1], x[2], 0);
        case N_quotactl: { if ((u32)x[0] != 0x80000700u || !runs("/storage_daemon")) break; if (!x[1] || !x[3]) return -EFAULT; if (!eq((const char*)x[1], "/dev/block/by-name/userdata")) break; struct Quota { u64 l[8]; u32 valid, pad; }; memset((void*)x[3], 0, sizeof(Quota)); return 0; }
        case N_openat: {
            const char* g = (const char*)x[1];
            if (ns && ns->rl && ids.e >= 10000 && g && g[0] == '/' && !g[1] && !(x[2] & 010000000)) return -13;
            if (g && (pre(g, "/dev/") || pre(g, "/sys/fs/selinux/") || pre(g, "/proc/"))) { i64 r = dev_open(g, (int)x[2]); if (r != -ENOENT) return r; }
            Path p1; if (int e = tr(g, p1, (x[2] & 3) != 0)) return e;
            return sc(N_openat, x[0], (u64)p1.p, x[2], x[3]);
        }
        case N_openat2: { P(1); return sc(N_openat2, x[0], (u64)p1.p, x[2], x[3]); }
        case N_readlinkat: {
            const char* g = (const char*)x[1];
            if (eq(g, "/proc/self/exe")) { extern const char* prog; u64 l = strlen(prog); if (l > x[3]) l = x[3]; memcpy((void*)x[2], prog, l); return (i64)l; }
            P(1); if (lent(x[0], p1.p)) return -EINVAL;
            i64 r = sc(N_readlinkat, x[0], (u64)p1.p, x[2], x[3]);
            return r > 0 ? back((char*)x[2], r) : r;
        }
        case N_newfstatat: {
            P(1); i64 r = sc(N_newfstatat, x[0], (u64)p1.p, x[2], x[3]);
            if (!r && (x[3] & 0x100) && (((KStat*)x[2])->mode & 0170000) == 0120000 && lent(x[0], p1.p))
                r = sc(N_newfstatat, x[0], (u64)p1.p, x[2], x[3] & ~0x100ul);
            return own(r, x[2], Of(x[0], p1.p));
        }
        case N_fstat: {
            i64 r = own(sc(N_fstat, x[0], x[1]), x[1], Of(x[0], 0));
            KStat* s = (KStat*)x[1];
            if (!r && s && ((!s->nlink && (s->mode & 0170000) == 0100000) || !(s->mode & 0170000))) {
                char l[48] = "/proc/self/fd/", t[24]; char* w = l + 14; int k = 0; u64 v = x[0];
                do t[k++] = (char)('0' + v % 10); while (v /= 10); while (k) *w++ = t[--k]; *w = 0;
                char g[32]; i64 n = sc(N_readlinkat, -100, (u64)l, (u64)g, 31); g[n > 0 ? n : 0] = 0;
                if ((s->mode & 0170000) == 0100000 && pre(g, "/memfd:ashmem")) { s->mode = 020666; s->rdev = (10 << 8) | 58; }
                else if (!(s->mode & 0170000) && eq(g, "anon_inode:sync_file")) { s->mode |= 0020000; }
            }
            return r;
        }
        case N_pselect6: case N_ppoll: case N_epoll_pwait: case N_rt_sigsuspend: case N_rt_sigtimedwait: {
            const u64 keep = (1ul << 30);
            int i = nr == N_rt_sigsuspend ? 0 : nr == N_rt_sigtimedwait ? 0 : nr == N_pselect6 ? 5 : nr == N_ppoll ? 3 : 4;
            if (nr == N_pselect6) { u64* q = (u64*)x[5]; if (!q || !q[0]) return sc(nr, x[0], x[1], x[2], x[3], x[4], x[5]); u64 m = *(u64*)q[0] & ~keep; u64 n[2] = {(u64)&m, q[1]}; return sc(nr, x[0], x[1], x[2], x[3], x[4], (u64)n); }
            if (!x[i]) return sc(nr, x[0], x[1], x[2], x[3], x[4], x[5]);
            u64 m = *(u64*)x[i] & ~(nr == N_rt_sigtimedwait ? 0ul : keep);
            u64 y[6] = {x[0], x[1], x[2], x[3], x[4], x[5]}; y[i] = (u64)&m;
            return sc(nr, y[0], y[1], y[2], y[3], y[4], y[5]);
        }
        case N_rt_sigaction: {
            const u64 keep = (1ul << 30);
            if (x[0] == 31) { if (x[2]) memset((void*)x[2], 0, 32); return 0; }
            if (!x[1]) return sc(N_rt_sigaction, x[0], 0, x[2], x[3]);
            u64 a[4]; memcpy(a, (void*)x[1], 32); a[3] &= ~keep;
            return sc(N_rt_sigaction, x[0], (u64)a, x[2], x[3]);
        }
        case N_rt_sigprocmask: {
            const u64 keep = (1ul << 30);
            if (!x[1]) return sc(N_rt_sigprocmask, x[0], 0, x[2], x[3]);
            u64 m = *(u64*)x[1]; if (x[0] != 1) m &= ~keep;
            return sc(N_rt_sigprocmask, x[0], (u64)&m, x[2], x[3]);
        }
        case N_capget: { if (x[1]) { u32* d = (u32*)x[1]; bool r = ids.e == 0; for (int i = 0; i < 2; i++) { d[i * 3] = r ? ~0u : 0; d[i * 3 + 1] = r ? ~0u : 0; d[i * 3 + 2] = 0; } } else *(u32*)x[0] = 0x20080522; return 0; }
        case N_capset: return 0;
        case N_settimeofday: return x[0] ? -EPERM : 0;
        case N_setpriority: { i64 r = rank(x[0], x[1], (i32)x[2]); return r == -EPERM || r == -13 ? 0 : r; }
        case N_sched_setscheduler: return real_time(x[0], (u32)x[1], sc(N_sched_setscheduler, x[0], x[1], x[2]));
        case N_syslog: case N_sched_setparam: { i64 r = sc(nr, x[0], x[1], x[2]); return r == -EPERM || r == -13 ? 0 : r; }
        case N_reboot: say("msh: %d asks for a restart (%x)\n", (u64)mypid(), x[2]); if (arena_have() && A->init_pid) { if (A->init_pid == mypid()) sc(N_exit_group, (u32)x[2] == 0x4321fedc ? 43 : 42); sc(N_kill, A->init_pid, 9); } return 0;
        case N_setregid: case N_setgid: case N_setreuid: case N_setuid: case N_setresuid: case N_setresgid: return setid(nr, x);
        case N_setfsuid: { u32 o = ids.e; if ((u32)x[0] != ~0u) ids.e = (u32)x[0]; return o; }
        case N_setfsgid: { u32 o = ids.ge; if ((u32)x[0] != ~0u) ids.ge = (u32)x[0]; return o; }
        case N_getresuid: *(u32*)x[0] = ids.r; *(u32*)x[1] = ids.e; *(u32*)x[2] = ids.s; return 0;
        case N_getresgid: *(u32*)x[0] = ids.gr; *(u32*)x[1] = ids.ge; *(u32*)x[2] = ids.gs; return 0;
        case N_getuid: return ids.r;
        case N_geteuid: return ids.e;
        case N_getgid: return ids.gr;
        case N_getegid: return ids.ge;
        case N_getgroups: { if ((int)x[0] == 0) return ids.ngr; if ((int)x[0] < ids.ngr) return -EINVAL; memcpy((void*)x[1], ids.grp, (u64)ids.ngr * 4); return ids.ngr; }
        case N_setgroups: if (x[0] > 64) return -EINVAL; ids.ngr = (i32)x[0]; memcpy(ids.grp, (void*)x[1], x[0] * 4); return 0;
        case N_kill: { i64 p = real_pid((int)x[0]); if (!may_kill(p)) return p == -1 ? -3 : -EPERM; return sc(N_kill, p, x[1]); }
        case N_set_tid_address: case N_gettid: return seen_pid(sc(nr, x[0]));
        case N_tkill: return sc(N_tkill, real_pid((int)x[0]), x[1]);
        case N_tgkill: case N_rt_tgsigqueueinfo: { i64 p = real_pid((int)x[0]), t = real_pid((int)x[1]); if (p != mypid() && !ours(p)) return -EPERM; return sc(nr, p, t, x[2], x[3]); }
        case N_getpid: return seen_pid(mypid());
        case N_getppid: return seen_pid(sc(N_getppid));
        case N_socket: { i64 r; return net_socket(x, r) ? r : sc(N_socket, x[0], x[1], x[2]); }
        case N_setsockopt: { i64 r; if (net_opt(x, r)) return r; if (x[1] == 1 && x[2] == 16 && x[3] && *(int*)x[3]) passcred = true; if (x[1] == 1 && (x[2] == 32 || x[2] == 33)) return sc(N_setsockopt, x[0], 1, x[2] == 32 ? 7 : 8, x[3], x[4]); return sc(N_setsockopt, x[0], x[1], x[2], x[3], x[4]); }
        case N_getsockopt: {
            if (x[1] == 1 && x[2] == 31 && arena_have()) { Ucred c; u32 l = 12; i64 r = sc(N_getsockopt, x[0], 1, 17, (u64)&c, (u64)&l); if (r) return r; Task* t = task_find(c.pid); const char* q = t ? t->ctx : "u:r:init:s0"; u32 n = (u32)strlen(q) + 1; if (*(u32*)x[4] < n) { *(u32*)x[4] = n; return -34; } memcpy((void*)x[3], q, n); *(u32*)x[4] = n; return 0; }
            i64 r = sc(N_getsockopt, x[0], x[1], x[2], x[3], x[4]); if (!r && x[1] == 1 && x[2] == 17) fix_cred((Ucred*)x[3]); return r;
        }
        case N_recvfrom: { i64 r = sc(N_recvfrom, x[0], x[1], x[2], x[3], x[4], x[5]); if (r >= 0) net_name(x[4], (u32*)x[5], false); return r; }
        case N_recvmsg: {
            i64 r = sc(N_recvmsg, x[0], x[1], x[2]); if (r >= 0) net_name(*(u64*)x[1], (u32*)(x[1] + 8), false);
            if (r >= 0 && passcred) { u64* h = (u64*)x[1]; u8* c = (u8*)h[4], *e = c + h[5]; while (h[4] && c + 16 <= e) { u64 l = *(u64*)c; if (l < 16) break; if (*(int*)(c + 8) == 1 && *(int*)(c + 12) == 2) fix_cred((Ucred*)(c + 16)); c += (l + 7) & ~7ul; } }
            return r;
        }
        case N_uname: { i64 r = sc(N_uname, x[0]); char* u = (char*)x[0]; if (!r) memcpy(u + 130, "5.10.210", 9); return r; }
        case N_prctl: { int o = (int)x[0]; if (o == 22) return x[1] == 2 && !x[2] ? -14 : 0; if (o == 38 || o == 54 || o == 60) return 0; if (o == 23 || o == 24 || o == 47 || o == 28 || o == 8 || o == 35) return o == 23 ? 1 : 0; if (o == 27) return 0; return sc(N_prctl, x[0], x[1], x[2], x[3], x[4]); }
        case N_seccomp: return x[0] == 1 && !x[2] ? -14 : 0;
        case N_bind: { i64 q; if (net_bind(x, false, q)) return q; q = with_sun(nr, x, 1, 2); if (q == -13 || q == -1) { int dom = 0; u32 l = 4; if (!sc(N_getsockopt, x[0], 1, 39, (u64)&dom, (u64)&l) && dom == 16) return 0; } return q; }
        case N_connect: { i64 r; if (net_bind(x, true, r)) return r; return with_sun(nr, x, 1, 2); }
        case N_sendto: { i64 r; if (net_send(x, r)) return r; return x[4] ? with_sun(nr, x, 4, 5) : sc(N_sendto, x[0], x[1], x[2], x[3], 0, 0); }
        case N_getsockname: case N_getpeername: { i64 r = sc(nr, x[0], x[1], x[2]); if (!r && x[1]) { unsun(x[1], (u32*)x[2]); net_name(x[1], (u32*)x[2], nr == N_getsockname); } return r; }
        case N_sendmsg: { i64 z; if (net_sendmsg(x, z)) return z; u64 h[7]; memcpy(h, (void*)x[1], 56); if (!h[0]) return sc(N_sendmsg, x[0], x[1], x[2]); Sun o; char g[110]; u64 len = (u32)h[1]; h[0] = (u64)sun(h[0], len, o, g); h[1] = len; return sc(N_sendmsg, x[0], (u64)h, x[2]); }
        case N_execve: return do_exec((const char*)x[0], (char**)x[1], (char**)x[2]);
        case N_execveat: return -ENOSYS;
        case N_bpf: return net_bpf((int)x[0], (u32*)x[1], x[2]);
        case N_madvise: return sc(N_madvise, x[0], x[1], x[2]);
        case N_mmap: { bool m; i64 r = binder_mmap(x, m); if (m) return r; return sc(N_mmap, x[0], x[1], x[2] & 7, x[3] & ~0x1040ul, x[4], x[5]); }
    }
    return sc(nr, x[0], x[1], x[2], x[3], x[4], x[5]);
}

extern "C" i64 rt_sys(u64* x) {
    if (!trace) return go(x);
    u64 a = x[0], b = x[1], c = x[2], nr = x[8];
    i64 r = go(x);
    bool p0 = (nr == N_execve || nr == N_chdir || nr == N_statfs || nr == N_open || nr == N_stat || nr == N_lstat || nr == N_access);
    bool p1 = (nr == N_openat || nr == N_newfstatat || nr == N_faccessat || nr == N_faccessat2 || nr == N_readlinkat || nr == N_statx || nr == N_mkdirat || nr == N_unlinkat);
    say("[%d] sc/%d(%x%s%s, %x%s%s, %x) = %d\n", sc(N_gettid), nr, a, p0 ? " " : "", p0 ? (char*)a : "", b, p1 ? " " : "", p1 ? (char*)b : "", c, r);
    return r;
}
