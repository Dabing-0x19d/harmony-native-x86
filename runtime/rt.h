// msh x86_64 Linux runtime: ported from Droidmony (NarYuki/Droidmony).
// Runs HarmonyOS x86_64 programs as ordinary Linux processes without VM/emulator.
#pragma once
extern bool skip_dma_buf_names;
typedef unsigned long u64; typedef long i64; typedef unsigned int u32; typedef int i32;
typedef unsigned short u16; typedef unsigned char u8; typedef signed char i8;

#define RT_BASE 0x2000000000ul   // link address; seccomp filter lets calls from here through
#define RT_END  0x2000400000ul

static inline i64 sc(long n, u64 a=0, u64 b=0, u64 c=0, u64 d=0, u64 e=0, u64 f=0) {
    i64 ret;
    register u64 r10 asm("r10") = d;
    register u64 r8  asm("r8")  = e;
    register u64 r9  asm("r9")  = f;
    asm volatile("syscall"
        : "=a"(ret)
        : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory");
    return ret;
}

// x86_64 Linux syscall numbers
enum {
    N_read = 0, N_write = 1, N_open = 2, N_close = 3, N_stat = 4, N_fstat = 5, N_lstat = 6,
    N_lseek = 8, N_mmap = 9, N_mprotect = 10, N_munmap = 11,
    N_rt_sigaction = 13, N_rt_sigprocmask = 14, N_rt_sigreturn = 15, N_ioctl = 16,
    N_pread64 = 17, N_pwrite64 = 18, N_access = 21, N_pipe = 22, N_sched_yield = 24,
    N_madvise = 28, N_getpid = 39,
    N_socket = 41, N_connect = 42, N_accept = 43, N_sendto = 44, N_recvfrom = 45,
    N_sendmsg = 46, N_recvmsg = 47, N_bind = 49, N_getsockname = 51, N_getpeername = 52,
    N_setsockopt = 54, N_getsockopt = 55,
    N_execve = 59, N_exit = 60, N_kill = 62, N_uname = 63, N_fcntl = 72,
    N_truncate = 76, N_ftruncate = 77, N_getcwd = 79, N_chdir = 80,
    N_rename = 82, N_mkdir = 83, N_rmdir = 84, N_creat = 85, N_link = 86,
    N_unlink = 87, N_symlink = 88, N_readlink = 89, N_chmod = 90, N_fchmod = 91,
    N_chown = 92, N_fchown = 93, N_lchown = 94,
    N_getuid = 102, N_syslog = 103, N_getgid = 104, N_setuid = 105, N_setgid = 106,
    N_geteuid = 107, N_getegid = 108, N_getppid = 110,
    N_setreuid = 113, N_setregid = 114, N_getgroups = 115, N_setgroups = 116,
    N_setresuid = 117, N_getresuid = 118, N_setresgid = 119, N_getresgid = 120,
    N_getpgid = 121, N_setfsuid = 122, N_setfsgid = 123,
    N_capget = 125, N_capset = 126, N_rt_sigtimedwait = 128, N_rt_sigsuspend = 130,
    N_sigaltstack = 131, N_utime = 132, N_mknod = 133, N_statfs = 137,
    N_getpriority = 140, N_setpriority = 141, N_sched_setparam = 142, N_sched_setscheduler = 144,
    N_pivot_root = 155, N_prctl = 157, N_chroot = 161, N_settimeofday = 164,
    N_mount = 165, N_umount2 = 166, N_reboot = 169, N_sethostname = 170, N_setdomainname = 171,
    N_quotactl = 179, N_gettid = 186,
    N_setxattr = 188, N_lsetxattr = 189, N_fsetxattr = 190,
    N_getxattr = 191, N_lgetxattr = 192, N_fgetxattr = 193,
    N_listxattr = 194, N_llistxattr = 195, N_flistxattr = 196,
    N_removexattr = 197, N_lremovexattr = 198, N_fremovexattr = 199,
    N_tkill = 200, N_futex = 202, N_sched_setaffinity = 203,
    N_set_tid_address = 218, N_clock_gettime = 228, N_exit_group = 231,
    N_epoll_wait = 232, N_epoll_ctl = 233, N_tgkill = 234, N_utimes = 235,
    N_inotify_init = 253, N_inotify_add_watch = 254,
    N_openat = 257, N_mkdirat = 258, N_mknodat = 259, N_fchownat = 260, N_futimesat = 261,
    N_newfstatat = 262, N_unlinkat = 263, N_renameat = 264, N_linkat = 265,
    N_symlinkat = 266, N_readlinkat = 267, N_fchmodat = 268, N_faccessat = 269,
    N_pselect6 = 270, N_ppoll = 271, N_unshare = 272, N_utimensat = 280, N_epoll_pwait = 281,
    N_timerfd_create = 283, N_eventfd = 284, N_accept4 = 288, N_eventfd2 = 290,
    N_epoll_create1 = 291, N_pipe2 = 293, N_inotify_init1 = 294, N_rt_tgsigqueueinfo = 297,
    N_setns = 308, N_renameat2 = 316, N_seccomp = 317, N_getrandom = 318,
    N_memfd_create = 319, N_bpf = 321, N_execveat = 322, N_statx = 332,
    N_pidfd_open = 434, N_openat2 = 437, N_faccessat2 = 439, N_fchmodat2 = 452,
};

enum {
    EPERM=1, ENOENT=2, EINTR=4, EBADF=9, EAGAIN=11, ENOMEM=12, EACCES=13, EFAULT=14,
    EEXIST=17, EINVAL=22, ENOTTY=25, ENAMETOOLONG=36, ENOSYS=38, ENODATA=61, EOPNOTSUPP=95
};

// x86_64 struct stat (144 bytes)
struct KStat {
    u64 dev, ino, nlink;
    u32 mode, uid, gid, pad0;
    u64 rdev;
    i64 size;
    i64 blksize, blocks;
    u64 atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
    i64 reserved[3];
};
static_assert(sizeof(KStat) == 144);

extern "C" {
    void* memcpy(void*, const void*, u64);
    void* memset(void*, int, u64);
    int memcmp(const void*, const void*, u64);
    u64 strlen(const char*);
}
static inline bool eq(const char* a, const char* b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static inline bool pre(const char* s, const char* p) { while (*p) if (*s++ != *p++) return false; return true; }
void say(const char* f, ...);
[[noreturn]] void die(const char* f, ...);
extern char root[256]; extern int rootlen; extern int trace; extern const char* prog; extern bool pac_trap;
extern "C" i64 rt_sys(u64* x);
int install_filter(); void install_sigsys(); void install_sigill(); void lone_page();
