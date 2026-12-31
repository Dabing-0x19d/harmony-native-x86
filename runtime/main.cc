// Start of a HarmonyOS x86_64 process: maps program & ld-musl-x86_64.so.1, builds stack, installs seccomp, jumps to entry.
#include "arena.h"
void daemon_main();
#include <stdarg.h>

struct __attribute__((packed, may_alias)) U8 { u64 v; };
extern "C" {
void* memcpy(void* d, const void* s, u64 n) {
    u8* a = (u8*)d; const u8* b = (const u8*)s;
    for (; n >= 8; n -= 8, a += 8, b += 8) ((U8*)a)->v = ((const U8*)b)->v;
    while (n--) { *a++ = *b++; asm volatile(""); }
    return d;
}
void* memset(void* d, int c, u64 n) {
    u8* a = (u8*)d;
    while (n--) { *a++ = (u8)c; asm volatile(""); }
    return d;
}
int memcmp(const void* a, const void* b, u64 n) {
    const u8* x = (const u8*)a, *y = (const u8*)b;
    for (; n--; x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
u64 strlen(const char* s) {
    const char* p = s;
    while (*p) { p++; asm volatile(""); }
    return (u64)(p - s);
}
void rt_jump(u64 sp, u64 pc);
void rt_entry();
}

char root[256]; int rootlen; int trace; const char* prog;
bool storage_manager, pac_trap;

static int fmt(char* b, int cap, const char* f, va_list a) {
    int n = 0;
    auto put = [&](char c) { if (n < cap - 1) b[n++] = c; };
    for (; *f; f++) {
        if (*f != '%') { put(*f); continue; }
        f++;
        if (*f == 's') { const char* s = va_arg(a, const char*); if (!s) s = "(null)"; while (*s) put(*s++); }
        else if (*f == 'd' || *f == 'x') {
            u64 v = va_arg(a, u64);
            int base = *f == 'd' ? 10 : 16;
            if (base == 10 && (i64)v < 0) { put('-'); v = -v; }
            char t[24]; int k = 0;
            do t[k++] = "0123456789abcdef"[v % base]; while (v /= base);
            while (k) put(t[--k]);
        } else put(*f);
    }
    b[n] = 0;
    return n;
}

void say(const char* f, ...) {
    char b[700]; va_list a; va_start(a, f); int n = fmt(b, 700, f, a); va_end(a);
    char p[300]; int d = 2;
    if (rootlen) {
        memcpy(p, root, rootlen); memcpy(p + rootlen, "/../run/rt.log", 15);
        d = (int)sc(N_openat, -100, (u64)p, 02101 | 02000000, 0600);
        if (d < 0) d = 2;
    }
    sc(N_write, d, (u64)b, n);
    if (d != 2) sc(N_close, d);
}

void die(const char* f, ...) {
    char b[700]; va_list a; va_start(a, f); int n = fmt(b, 699, f, a); va_end(a);
    b[n] = '\n';
    sc(N_write, 2, (u64)b, n + 1);
    for (;;) sc(N_exit_group, 127);
}

struct Eh { u8 id[16]; u16 type, mach; u32 ver; u64 entry, phoff, shoff; u32 flags; u16 ehsize, phsize, phnum, shsize, shnum, shstr; };
struct Ph { u32 type, flags; u64 off, va, pa, fsz, msz, align; };
struct Img { u64 entry, phdr, base; int phnum; char interp[200]; };

static i64 openg(const char* p) {
    char b[600];
    if (rootlen + strlen(p) >= 600) return -ENAMETOOLONG;
    memcpy(b, root, rootlen);
    memcpy(b + rootlen, p, strlen(p) + 1);
    return sc(N_openat, -100, (u64)b, 02000000);
}

static int load(const char* p, Img& r, bool libc) {
    (void)libc;
    i64 fd = openg(p);
    if (fd < 0) return (int)fd;
    Eh e;
    if (sc(N_pread64, fd, (u64)&e, 64, 0) != 64 || *(u32*)e.id != 0x464c457f || e.mach != 62 || e.phnum > 32) {
        sc(N_close, fd);
        return -8; // ENOEXEC
    }
    Ph h[32];
    sc(N_pread64, fd, (u64)h, (u64)e.phnum * 56, e.phoff);
    u64 lo = ~0ul, hi = 0;
    r.interp[0] = 0; r.phdr = 0;
    for (int i = 0; i < e.phnum; i++) {
        if (h[i].type == 1) {
            if (h[i].va < lo) lo = h[i].va;
            if (h[i].va + h[i].msz > hi) hi = h[i].va + h[i].msz;
        }
        if (h[i].type == 3 && h[i].fsz < 200)
            sc(N_pread64, fd, (u64)r.interp, h[i].fsz, h[i].off);
    }
    lo &= ~4095ul;
    hi = (hi + 4095) & ~4095ul;
    u64 m = sc(N_mmap, e.type == 2 ? lo : 0, hi - lo, 0, 0x22 | (e.type == 2 ? 0x100000 : 0), -1, 0);
    if (m > -4096ul) { sc(N_close, fd); return (int)m; }
    r.base = m - lo;
    for (int i = 0; i < e.phnum; i++) if (h[i].type == 1) {
        int pr = (h[i].flags & 4 ? 1 : 0) | (h[i].flags & 2 ? 2 : 0) | (h[i].flags & 1 ? 4 : 0);
        u64 a = r.base + (h[i].va & ~4095ul);
        u64 fe = r.base + h[i].va + h[i].fsz;
        u64 me = r.base + h[i].va + h[i].msz;
        u64 fpe = (fe + 4095) & ~4095ul;
        if (h[i].fsz) {
            i64 k = sc(N_mmap, a, fe - a, pr, 0x12, fd, h[i].off & ~4095ul);
            if (k < 0 && k > -4096) { sc(N_close, fd); return (int)k; }
        } else fpe = a;
        if (me > fe) {
            if ((pr & 2) && fe < fpe) memset((void*)fe, 0, fpe - fe);
            u64 z = (me + 4095) & ~4095ul;
            if (z > fpe) sc(N_mmap, fpe, z - fpe, pr, 0x32, -1, 0);
        }
        if (e.phoff >= h[i].off && e.phoff < h[i].off + h[i].fsz)
            r.phdr = r.base + h[i].va + e.phoff - h[i].off;
    }
    r.entry = r.base + e.entry;
    r.phnum = e.phnum;
    sc(N_close, fd);
    return 0;
}

extern "C" void rt_main(u64* sp) {
    int argc = (int)sp[0];
    char** av = (char**)(sp + 1);
    if (argc == 3 && eq(av[1], "-d")) {
        rootlen = (int)strlen(av[2]);
        if (rootlen > 250) die("path");
        memcpy(root, av[2], rootlen + 1);
        daemon_main();
    }
    if (argc == 3 && eq(av[1], "-b")) {
        rootlen = (int)strlen(av[2]);
        if (rootlen > 250) die("path");
        memcpy(root, av[2], rootlen + 1);
        if (!arena_look()) die("no HarmonyOS here");
        rootlen = 0;
        binder_show();
        sc(N_exit_group, 0);
    }
    if (argc < 4) die("usage: msh ROOT PROGRAM ARGV0 [ARGS...]");
    char* r = av[1];
    u64 token = 0;
    if (*r == 'T') {
        for (r++; *r >= '0' && *r <= '9'; r++) token = token * 10 + (u64)(*r - '0');
        if (*r++ != ':') die("msh: bad token");
    }
    bool inherited = *r == '+'; if (inherited) r++;
    if (*r == '!') { trace = 1; r++; }
    bool first = *r == '1'; if (first) r++;
    rootlen = (int)strlen(r);
    if (rootlen >= 255 || r[0] != '/') die("msh: bad root");
    memcpy(root, r, rootlen + 1);
    storage_manager = argc > 4 && eq(av[2], "/system/bin/sa_main") && eq(av[4], "/system/profile/storage_manager.json");
    prog = av[2];

    char** ev = av + argc + 1;
    int ne = 0; while (ev[ne]) ne++;
    u64* aux = (u64*)(ev + ne + 1);
    int na = 0; while (aux[na * 2]) na++; na++;

    install_sigsys();
    Img m, in; in.entry = 0;
    int e = load(av[2], m, false);
    if (e) die("msh: %s: error %d", av[2], (u64)(i64)-e);
    if (m.interp[0] && (e = load(m.interp, in, true)))
        die("msh: %s: error %d", m.interp, (u64)(i64)-e);

    int gc = argc - 3;
    u64 nv = (u64)(1 + gc + 1 + ne + 1 + na * 2);
    u64* v = (u64*)(((u64)__builtin_alloca(nv * 8 + 32) + 15) & ~15ul);
    u64* w = v;
    *w++ = (u64)gc;
    for (int i = 0; i < gc; i++) *w++ = (u64)av[3 + i];
    *w++ = 0;
    for (int i = 0; i < ne; i++) *w++ = (u64)ev[i];
    *w++ = 0;
    for (int i = 0; i < na; i++) {
        u64 k = aux[i * 2], x = aux[i * 2 + 1];
        if (k == 3) x = m.phdr;
        else if (k == 5) x = (u64)m.phnum;
        else if (k == 7) x = in.entry ? in.base : 0;
        else if (k == 9) x = m.entry;
        else if (k == 31) x = (u64)av[2];
        else if (k >= 11 && k <= 14) x = 0; // AT_UID..AT_EGID -> 0 (root inside HarmonyOS)
        else if (k == 23) x = 0;            // AT_SECURE -> 0
        *w++ = k; *w++ = x;
    }

    arena_attach();
    if (token && arena_have()) ids.token = token;
    if (first) {
        if (!arena_have()) die("msh: start `msh -d ROOT` first");
        A->init_pid = mypid();
    }
    if (!inherited) sc(N_chdir, (u64)root);
    {
        const char* n = av[2];
        for (const char* q = n; *q; q++) if (*q == '/') n = q + 1;
        sc(N_prctl, 15, (u64)n); // PR_SET_NAME
    }
    lone_page();
    if (!inherited && (e = install_filter())) die("msh: seccomp: error %d", (u64)(i64)-e);
    rt_jump((u64)v, in.entry ? in.entry : m.entry);
}
