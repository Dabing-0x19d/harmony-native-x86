// seccomp-BPF filter + SIGSYS dispatcher for x86_64 Linux.
#include "rt.h"
#include "calls.h"

struct Bpf { u16 code; u8 jt, jf; u32 k; };
struct Prog { u16 len; Bpf* f; };

static const u16 nrs[] = {
#define X(n) n,
CALLS(X)
#undef X
};
enum { NC = sizeof(nrs) / 2 };

int install_filter() {
    for (int i = 1; i < NC; i++) if (nrs[i] <= nrs[i - 1]) die("msh: calls.h not sorted at %d", (u64)i);
    static Bpf f[800];
    int n = 0;
    auto op = [&](u16 c, u32 k, u8 t = 0, u8 e = 0) { f[n++] = {c, t, e, k}; };
    op(0x20, 0); // ld seccomp_data.nr
    u32 b[2 * NC + 2];
    int nb = 0;
    for (int i = 0; i < NC; i++) {
        if (!i || nrs[i] != nrs[i - 1] + 1) b[nb++] = nrs[i];
        if (i == NC - 1 || nrs[i + 1] != nrs[i] + 1) b[nb++] = nrs[i] + 1;
    }
    struct R {
        static void go(Bpf* f, int& n, u32* b, int lo, int hi) {
            if (lo == hi) { f[n++] = {0x06, 0, 0, (lo & 1) ? 1u : 0x7fff0000u}; return; }
            int m = (lo + hi) / 2;
            int at = n++;
            int l0 = n;
            go(f, n, b, lo, m);
            int len = n - l0;
            f[at] = {0x35, 0, 0, b[m]};
            if (len > 255) die("msh: filter too long");
            f[at].jt = (u8)len;
            go(f, n, b, m + 1, hi);
        }
    };
    R::go(f, n, b, 0, nb);
    int end = n;
    for (int i = 1; i < end; i++) if (f[i].code == 0x06 && f[i].k == 1) f[i] = {0x05, 0, 0, (u32)(end - i - 1)};
    // Check instruction_pointer in [RT_BASE, RT_END) -> ALLOW, else TRAP
    op(0x20, 12); op(0x15, (u32)(RT_BASE >> 32), 0, 2);
    op(0x20, 8);  op(0x35, (u32)(RT_END - RT_BASE), 0, 1);
    op(0x06, 0x00030000); // SECCOMP_RET_TRAP
    op(0x06, 0x7fff0000); // SECCOMP_RET_ALLOW
    Prog p = {(u16)n, f};
    i64 r = sc(N_prctl, 38, 1, 0, 0, 0); // PR_SET_NO_NEW_PRIVS
    if (r) return (int)r;
    return (int)sc(N_prctl, 22, 2, (u64)&p); // PR_SET_SECCOMP, SECCOMP_MODE_FILTER
}

struct Info { int sig, err, code, pad; u64 addr; int nr; u32 arch; };

// x86_64 ucontext_t layout verified against kernel/glibc headers:
// gregs at offset 40, uc_sigmask at offset 296.
struct Uc {
    u64 flags, link, ss_sp;
    int ss_flags, p0;
    u64 ss_size;
    u64 gregs[23];
    u64 fpregs;
    u64 reserved1[8];
    u64 mask;
};
static_assert(__builtin_offsetof(Uc, gregs) == 40);
static_assert(__builtin_offsetof(Uc, mask) == 296);

enum {
    G_R8=0, G_R9=1, G_R10=2, G_RDI=8, G_RSI=9, G_RDX=12, G_RAX=13, G_RSP=15, G_RIP=16
};

extern "C" void rt_sigreturn();
static u64 nsig;

static void on_sys(int, Info* i, Uc* u) {
    if (i->code != 1) return; // SYS_SECCOMP
    u64 rip = u->gregs[G_RIP];
    u64 nr = u->gregs[G_RAX];
    if (rip - RT_BASE < RT_END - RT_BASE) {
        say("[refused inside msh] call %d at %x\n", nr, rip);
        u->gregs[G_RAX] = (u64)-ENOSYS;
        return;
    }
    if (trace && __atomic_fetch_add(&nsig, 1, 0) < 400)
        say("[sigsys] call %d from %x\n", nr, rip);
    const u64 keep = (1ul << 30); // never mask SIGSYS (31)
    if (nr == N_rt_sigprocmask) {
        u64 o = u->mask;
        u64* s = (u64*)u->gregs[G_RSI];
        if (s) {
            u64 m = *s;
            u64 how = u->gregs[G_RDI];
            u->mask = (how == 0) ? (o | m) : (how == 1) ? (o & ~m) : m;
            u->mask &= ~keep;
        }
        if (u->gregs[G_RDX]) *(u64*)u->gregs[G_RDX] = o;
        u->gregs[G_RAX] = 0;
        return;
    }
    u->mask &= ~keep;
    u64 x[9];
    x[0] = u->gregs[G_RDI];
    x[1] = u->gregs[G_RSI];
    x[2] = u->gregs[G_RDX];
    x[3] = u->gregs[G_R10];
    x[4] = u->gregs[G_R8];
    x[5] = u->gregs[G_R9];
    x[6] = 0; x[7] = 0;
    x[8] = nr;
    u->gregs[G_RAX] = (u64)rt_sys(x);
}

struct Ksa { void* h; u64 flags; void* rest; u64 mask; };
void install_sigill() {}
void install_sigsys() {
    Ksa a = {(void*)on_sys, 0x4 | 0x40000000 | 0x08000000 | 0x04000000 | 0x10000000, (void*)rt_sigreturn, 0};
    sc(N_rt_sigaction, 31, (u64)&a, 0, 8);
    u64 m = (1ul << 30);
    sc(N_rt_sigprocmask, 1, (u64)&m, 0, 8); // SIG_UNBLOCK
}
