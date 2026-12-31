// Native Linux SDL2 display & input host for HarmonyOS 7 x86_64 (mshdisp).
#include "../drivers/disp.h"
#include <SDL2/SDL.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <mutex>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

struct Buf {
    int fd;
    void* ptr;
    size_t map_sz;
    u32 w, h, stride, fmt;
};

static std::mutex g_buf_mu;
static std::unordered_map<u64, Buf> g_bufs;

static std::mutex g_fb_mu;
static std::vector<u32> g_fb;
static int g_sw = 1440, g_sh = 960, g_hz = 60, g_dpi = 160;
static std::atomic<bool> g_dirty{false};
static std::atomic<bool> g_snap{false};
static std::atomic<u64> g_frames{0};
static std::atomic<bool> g_quit{false};
static void on_sigusr1(int) { g_snap.store(true, std::memory_order_release); }

static std::mutex g_disp_mu;
static int g_disp_fd = -1;

static u64 now_ns() {
    timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (u64)t.tv_sec * 1000000000ull + (u64)t.tv_nsec;
}

static bool send_msg(int s, const DMsg& m, size_t n, int fd = -1) {
    iovec v = {(void*)&m, n};
    alignas(8) char c[CMSG_SPACE(4)];
    msghdr h{};
    h.msg_iov = &v; h.msg_iovlen = 1;
    if (fd >= 0) {
        memset(c, 0, sizeof c);
        h.msg_control = c; h.msg_controllen = sizeof c;
        cmsghdr* q = CMSG_FIRSTHDR(&h);
        q->cmsg_level = SOL_SOCKET; q->cmsg_type = SCM_RIGHTS; q->cmsg_len = CMSG_LEN(4);
        memcpy(CMSG_DATA(q), &fd, 4);
    }
    ssize_t r; do r = sendmsg(s, &h, MSG_NOSIGNAL); while (r < 0 && errno == EINTR);
    return r == (ssize_t)n;
}

static bool recv_msg(int s, DMsg& m) {
    iovec v = {&m, sizeof m};
    alignas(8) char c[CMSG_SPACE(4 * (D_MAXL + 2))];
    msghdr h{};
    h.msg_iov = &v; h.msg_iovlen = 1;
    h.msg_control = c; h.msg_controllen = sizeof c;
    ssize_t r; do r = recvmsg(s, &h, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
    if (r < (ssize_t)D_HEAD) return false;
    for (cmsghdr* q = CMSG_FIRSTHDR(&h); q; q = CMSG_NXTHDR(&h, q)) {
        if (q->cmsg_type == SCM_RIGHTS) {
            int nf = (int)((q->cmsg_len - CMSG_LEN(0)) / 4);
            int* fds = (int*)CMSG_DATA(q);
            for (int i = 0; i < nf; i++) close(fds[i]);
        }
    }
    return true;
}

static int make_memfd(size_t sz, u64& ino, void*& ptr) {
    int fd = (int)syscall(SYS_memfd_create, "mshbuf", 1 /* MFD_CLOEXEC */);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)sz) < 0) { close(fd); return -1; }
    struct stat st{};
    if (fstat(fd, &st) < 0) { close(fd); return -1; }
    ptr = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) { close(fd); return -1; }
    ino = (u64)st.st_ino;
    return fd;
}

static void blit_layer(const DLayer& L, bool blend) {
    Buf b{};
    {
        std::lock_guard<std::mutex> lk(g_buf_mu);
        auto it = g_bufs.find(L.ino);
        if (it == g_bufs.end()) return;
        b = it->second;
    }
    u32 bw = L.w ? L.w : b.w;
    u32 bh = L.h ? L.h : b.h;
    u32 stride = L.stride ? L.stride : b.stride;
    u32 fmt = L.fmt ? L.fmt : b.fmt;
    if (!bw || !bh || !stride) return;

    std::lock_guard<std::mutex> lk(g_fb_mu);
    const u8* src = (const u8*)b.ptr;
    int dx = L.dst[0], dy = L.dst[1];
    u32 dw = L.dst[2] > 0 ? (u32)L.dst[2] : bw;
    u32 dh = L.dst[3] > 0 ? (u32)L.dst[3] : bh;
    u32 cw = bw < dw ? bw : dw;
    u32 ch = bh < dh ? bh : dh;
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;
    if ((u32)dx >= (u32)g_sw || (u32)dy >= (u32)g_sh) return;
    if ((u32)dx + cw > (u32)g_sw) cw = (u32)g_sw - (u32)dx;
    if ((u32)dy + ch > (u32)g_sh) ch = (u32)g_sh - (u32)dy;

    for (u32 y = 0; y < ch; y++) {
        const u8* row = src + (size_t)y * stride;
        u32* dst = g_fb.data() + (size_t)(dy + y) * g_sw + dx;
        if (!blend && (fmt == 12 || fmt == 11)) {
            memcpy(dst, row, cw * 4);
        } else if (fmt == 12 || fmt == 11) {
            for (u32 x = 0; x < cw; x++) {
                u32 sr = row[x*4+0], sg = row[x*4+1], sb = row[x*4+2], sa = (fmt == 11) ? 255u : (u32)row[x*4+3];
                if (sa == 255) { dst[x] = sr | (sg << 8) | (sb << 16) | 0xff000000u; continue; }
                if (sa == 0) continue;
                u32 d = dst[x];
                u32 dr = d & 0xff, dg = (d >> 8) & 0xff, db = (d >> 16) & 0xff;
                u32 ia = 255 - sa;
                u32 rr = (sr * sa + dr * ia) / 255;
                u32 rg = (sg * sa + dg * ia) / 255;
                u32 rb = (sb * sa + db * ia) / 255;
                dst[x] = rr | (rg << 8) | (rb << 16) | 0xff000000u;
            }
        } else if (fmt == 20 || fmt == 19) {
            for (u32 x = 0; x < cw; x++) {
                u32 sb = row[x*4+0], sg = row[x*4+1], sr = row[x*4+2], sa = (fmt == 19) ? 255u : (u32)row[x*4+3];
                if (!blend || sa == 255) { dst[x] = sr | (sg << 8) | (sb << 16) | 0xff000000u; continue; }
                if (sa == 0) continue;
                u32 d = dst[x];
                u32 dr = d & 0xff, dg = (d >> 8) & 0xff, db = (d >> 16) & 0xff;
                u32 ia = 255 - sa;
                dst[x] = ((sr * sa + dr * ia) / 255) | (((sg * sa + dg * ia) / 255) << 8) | (((sb * sa + db * ia) / 255) << 16) | 0xff000000u;
            }
        } else if (fmt == 3) {
            const uint16_t* s16 = (const uint16_t*)row;
            for (u32 x = 0; x < cw; x++) {
                uint16_t v = s16[x];
                u8 R = (u8)((v >> 11) * 255 / 31);
                u8 G = (u8)(((v >> 5) & 63) * 255 / 63);
                u8 B = (u8)((v & 31) * 255 / 31);
                dst[x] = (u32)R | ((u32)G << 8) | ((u32)B << 16) | 0xff000000u;
            }
        } else {
            memcpy(dst, row, cw * 4);
        }
    }
}

static void handle_client(int fd) {
    bool is_disp = false;
    DMsg m;
    while (recv_msg(fd, m)) {
        if (m.type == D_ALLOC || m.type == D_PLAIN) {
            size_t map_sz = (m.type == D_ALLOC) ? (((size_t)m.size + 4095) & ~4095ull) + D_META : (((size_t)m.size + 4095) & ~4095ull);
            if (map_sz < 4096) map_sz = 4096;
            u64 ino = 0; void* ptr = nullptr;
            int bfd = make_memfd(map_sz, ino, ptr);
            if (bfd >= 0) {
                std::lock_guard<std::mutex> lk(g_buf_mu);
                g_bufs[ino] = Buf{bfd, ptr, map_sz, (u32)m.w, (u32)m.h, m.stride, m.fmt};
            }
            send_msg(fd, m, D_HEAD, bfd);
        } else if (m.type == D_FREE) {
            std::lock_guard<std::mutex> lk(g_buf_mu);
            auto it = g_bufs.find(m.seq);
            if (it != g_bufs.end()) {
                munmap(it->second.ptr, it->second.map_sz);
                close(it->second.fd);
                g_bufs.erase(it);
            }
        } else if (m.type == D_DISPLAY) {
            is_disp = true;
            { std::lock_guard<std::mutex> lk(g_disp_mu); g_disp_fd = fd; }
            DMsg r{}; r.type = D_HELLO; r.n = 1; r.w = g_sw; r.h = g_sh; r.hz = g_hz; r.dpi = g_dpi;
            send_msg(fd, r, D_HEAD);
            fprintf(stderr, "[mshdisp] composer connected -> %dx%d @ %dHz dpi=%d\n", g_sw, g_sh, g_hz, g_dpi);
        } else if (m.type == D_SHOW) {
            for (u32 i = 0; i < m.n && i < D_MAXL; i++) blit_layer(m.l[i], i > 0);
            if (m.n > 0) {
                g_frames++;
                g_dirty.store(true, std::memory_order_release);
            }
            DMsg r{}; r.type = D_DONE; r.seq = m.seq;
            send_msg(fd, r, D_HEAD);
        }
    }
    if (is_disp) {
        std::lock_guard<std::mutex> lk(g_disp_mu);
        if (g_disp_fd == fd) g_disp_fd = -1;
    }
    close(fd);
}

static void save_ppm(const char* path) {
    std::lock_guard<std::mutex> lk(g_fb_mu);
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", g_sw, g_sh);
    std::vector<u8> line((size_t)g_sw * 3);
    for (int y = 0; y < g_sh; y++) {
        const u32* row = g_fb.data() + (size_t)y * g_sw;
        for (int x = 0; x < g_sw; x++) {
            u32 p = row[x];
            line[x*3+0] = (u8)(p & 0xff);
            line[x*3+1] = (u8)((p >> 8) & 0xff);
            line[x*3+2] = (u8)((p >> 16) & 0xff);
        }
        fwrite(line.data(), 1, line.size(), f);
    }
    fclose(f);
}

static uint16_t sdl_to_linux_key(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return KEY_ESC;
        case SDL_SCANCODE_1: return KEY_1; case SDL_SCANCODE_2: return KEY_2; case SDL_SCANCODE_3: return KEY_3;
        case SDL_SCANCODE_4: return KEY_4; case SDL_SCANCODE_5: return KEY_5; case SDL_SCANCODE_6: return KEY_6;
        case SDL_SCANCODE_7: return KEY_7; case SDL_SCANCODE_8: return KEY_8; case SDL_SCANCODE_9: return KEY_9;
        case SDL_SCANCODE_0: return KEY_0; case SDL_SCANCODE_MINUS: return KEY_MINUS; case SDL_SCANCODE_EQUALS: return KEY_EQUAL;
        case SDL_SCANCODE_BACKSPACE: return KEY_BACKSPACE; case SDL_SCANCODE_TAB: return KEY_TAB;
        case SDL_SCANCODE_Q: return KEY_Q; case SDL_SCANCODE_W: return KEY_W; case SDL_SCANCODE_E: return KEY_E;
        case SDL_SCANCODE_R: return KEY_R; case SDL_SCANCODE_T: return KEY_T; case SDL_SCANCODE_Y: return KEY_Y;
        case SDL_SCANCODE_U: return KEY_U; case SDL_SCANCODE_I: return KEY_I; case SDL_SCANCODE_O: return KEY_O;
        case SDL_SCANCODE_P: return KEY_P; case SDL_SCANCODE_LEFTBRACKET: return KEY_LEFTBRACE;
        case SDL_SCANCODE_RIGHTBRACKET: return KEY_RIGHTBRACE; case SDL_SCANCODE_RETURN: return KEY_ENTER;
        case SDL_SCANCODE_LCTRL: return KEY_LEFTCTRL;
        case SDL_SCANCODE_A: return KEY_A; case SDL_SCANCODE_S: return KEY_S; case SDL_SCANCODE_D: return KEY_D;
        case SDL_SCANCODE_F: return KEY_F; case SDL_SCANCODE_G: return KEY_G; case SDL_SCANCODE_H: return KEY_H;
        case SDL_SCANCODE_J: return KEY_J; case SDL_SCANCODE_K: return KEY_K; case SDL_SCANCODE_L: return KEY_L;
        case SDL_SCANCODE_SEMICOLON: return KEY_SEMICOLON; case SDL_SCANCODE_APOSTROPHE: return KEY_APOSTROPHE;
        case SDL_SCANCODE_GRAVE: return KEY_GRAVE; case SDL_SCANCODE_LSHIFT: return KEY_LEFTSHIFT;
        case SDL_SCANCODE_BACKSLASH: return KEY_BACKSLASH;
        case SDL_SCANCODE_Z: return KEY_Z; case SDL_SCANCODE_X: return KEY_X; case SDL_SCANCODE_C: return KEY_C;
        case SDL_SCANCODE_V: return KEY_V; case SDL_SCANCODE_B: return KEY_B; case SDL_SCANCODE_N: return KEY_N;
        case SDL_SCANCODE_M: return KEY_M; case SDL_SCANCODE_COMMA: return KEY_COMMA; case SDL_SCANCODE_PERIOD: return KEY_DOT;
        case SDL_SCANCODE_SLASH: return KEY_SLASH; case SDL_SCANCODE_RSHIFT: return KEY_RIGHTSHIFT;
        case SDL_SCANCODE_LALT: return KEY_LEFTALT; case SDL_SCANCODE_SPACE: return KEY_SPACE;
        case SDL_SCANCODE_CAPSLOCK: return KEY_CAPSLOCK;
        case SDL_SCANCODE_F1: return KEY_F1; case SDL_SCANCODE_F2: return KEY_F2; case SDL_SCANCODE_F3: return KEY_F3;
        case SDL_SCANCODE_F4: return KEY_F4; case SDL_SCANCODE_F5: return KEY_F5; case SDL_SCANCODE_F6: return KEY_F6;
        case SDL_SCANCODE_F7: return KEY_F7; case SDL_SCANCODE_F8: return KEY_F8; case SDL_SCANCODE_F9: return KEY_F9;
        case SDL_SCANCODE_F10: return KEY_F10; case SDL_SCANCODE_F11: return KEY_F11; case SDL_SCANCODE_F12: return KEY_F12;
        case SDL_SCANCODE_UP: return KEY_UP; case SDL_SCANCODE_DOWN: return KEY_DOWN;
        case SDL_SCANCODE_LEFT: return KEY_LEFT; case SDL_SCANCODE_RIGHT: return KEY_RIGHT;
        case SDL_SCANCODE_HOME: return KEY_HOME; case SDL_SCANCODE_END: return KEY_END;
        case SDL_SCANCODE_PAGEUP: return KEY_PAGEUP; case SDL_SCANCODE_PAGEDOWN: return KEY_PAGEDOWN;
        case SDL_SCANCODE_DELETE: return KEY_DELETE; case SDL_SCANCODE_INSERT: return KEY_INSERT;
        case SDL_SCANCODE_RCTRL: return KEY_RIGHTCTRL; case SDL_SCANCODE_RALT: return KEY_RIGHTALT;
        case SDL_SCANCODE_LGUI: return KEY_LEFTMETA; case SDL_SCANCODE_RGUI: return KEY_RIGHTMETA;
        case SDL_SCANCODE_KP_ENTER: return KEY_KPENTER;
        default: return 0;
    }
}

static int open_fifo(const char* p) { return open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC); }
static void ev_push(int fd, uint16_t type, uint16_t code, int32_t val) {
    if (fd < 0) return;
    input_event ev{};
    gettimeofday(&ev.time, nullptr);
    ev.type = type; ev.code = code; ev.value = val;
    (void)write(fd, &ev, sizeof ev);
}

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGUSR1, on_sigusr1);
    const char* root = argc > 1 ? argv[1] : "./root";
    const char* shot = argc > 2 ? argv[2] : "./run/frame.ppm";
    if (const char* e = getenv("MSH_W")) g_sw = atoi(e);
    if (const char* e = getenv("MSH_H")) g_sh = atoi(e);
    if (const char* e = getenv("MSH_DPI")) g_dpi = atoi(e);
    if (const char* e = getenv("MSH_HZ")) g_hz = atoi(e);
    g_fb.assign((size_t)g_sw * g_sh, 0xff181818u);

    // Update input0 size file to match display resolution
    {
        char szp[512];
        snprintf(szp, sizeof szp, "%s/sys/devices/virtual/input/input0/size", root);
        if (FILE* f = fopen(szp, "w")) { fprintf(f, "%d %d\n", g_sw, g_sh); fclose(f); }
    }

    unlink(MSHDISP_HOST);
    int srv = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (srv < 0) { perror("socket"); return 1; }
    sockaddr_un a{}; a.sun_family = AF_UNIX; strcpy(a.sun_path, MSHDISP_HOST);
    if (bind(srv, (sockaddr*)&a, offsetof(sockaddr_un, sun_path) + strlen(MSHDISP_HOST) + 1) < 0) { perror("bind"); return 1; }
    chmod(MSHDISP_HOST, 0666);
    if (listen(srv, 64) < 0) { perror("listen"); return 1; }

    std::thread accept_th([&]() {
        while (!g_quit.load()) {
            int c = accept4(srv, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) { if (errno == EINTR) continue; break; }
            std::thread(handle_client, c).detach();
        }
    });
    accept_th.detach();

    fprintf(stderr, "[mshdisp] listening on %s (%dx%d @ %dHz, %d DPI)\n", MSHDISP_HOST, g_sw, g_sh, g_hz, g_dpi);

    bool use_sdl = (SDL_Init(SDL_INIT_VIDEO) == 0);
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    if (use_sdl) {
        win = SDL_CreateWindow("HarmonyOS 7.0 PC (Native Linux x86_64 - msh)",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, g_sw, g_sh,
            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
        if (win) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (ren) tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, g_sw, g_sh);
        if (!tex) { fprintf(stderr, "[mshdisp] SDL2 headless fallback: %s\n", SDL_GetError()); use_sdl = false; }
    } else {
        fprintf(stderr, "[mshdisp] SDL_Init failed (%s), running headless\n", SDL_GetError());
    }

    char p0[512], p2[512], p3[512];
    snprintf(p0, sizeof p0, "%s/dev/input/event0", root);
    snprintf(p2, sizeof p2, "%s/dev/input/event2", root);
    snprintf(p3, sizeof p3, "%s/dev/input/event3", root);
    int fd_touch = open_fifo(p0);
    int fd_kbd = open_fifo(p2);
    int fd_mouse = open_fifo(p3);
    bool down = false;
    int tid_seq = 1;

    auto clamp_xy = [&](int mx, int my, int& x, int& y) {
        int ww = g_sw, wh = g_sh; SDL_GetWindowSize(win, &ww, &wh);
        x = mx * g_sw / (ww ? ww : 1);
        y = my * g_sh / (wh ? wh : 1);
        if (x < 0) x = 0; if (x >= g_sw) x = g_sw - 1;
        if (y < 0) y = 0; if (y >= g_sh) y = g_sh - 1;
    };

    u64 last_vsync = 0, last_shot = 0;
    u64 period_ns = 1000000000ull / (u64)g_hz;
    u64 saved_frames = 0;

    while (!g_quit.load()) {
        if (use_sdl) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) { g_quit = true; break; }
                if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                    int x, y; clamp_xy(e.button.x, e.button.y, x, y);
                    down = true;
                    ev_push(fd_touch, EV_ABS, ABS_MT_SLOT, 0);
                    ev_push(fd_touch, EV_ABS, ABS_MT_TRACKING_ID, tid_seq++);
                    ev_push(fd_touch, EV_ABS, ABS_MT_POSITION_X, x);
                    ev_push(fd_touch, EV_ABS, ABS_MT_POSITION_Y, y);
                    ev_push(fd_touch, EV_ABS, ABS_X, x);
                    ev_push(fd_touch, EV_ABS, ABS_Y, y);
                    ev_push(fd_touch, EV_KEY, BTN_TOUCH, 1);
                    ev_push(fd_touch, EV_SYN, SYN_REPORT, 0);
                } else if (e.type == SDL_MOUSEMOTION && down) {
                    int x, y; clamp_xy(e.motion.x, e.motion.y, x, y);
                    ev_push(fd_touch, EV_ABS, ABS_MT_SLOT, 0);
                    ev_push(fd_touch, EV_ABS, ABS_MT_POSITION_X, x);
                    ev_push(fd_touch, EV_ABS, ABS_MT_POSITION_Y, y);
                    ev_push(fd_touch, EV_ABS, ABS_X, x);
                    ev_push(fd_touch, EV_ABS, ABS_Y, y);
                    ev_push(fd_touch, EV_SYN, SYN_REPORT, 0);
                } else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT && down) {
                    down = false;
                    ev_push(fd_touch, EV_ABS, ABS_MT_SLOT, 0);
                    ev_push(fd_touch, EV_ABS, ABS_MT_TRACKING_ID, -1);
                    ev_push(fd_touch, EV_KEY, BTN_TOUCH, 0);
                    ev_push(fd_touch, EV_SYN, SYN_REPORT, 0);
                } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT) {
                    ev_push(fd_mouse, EV_KEY, BTN_RIGHT, 1);
                    ev_push(fd_mouse, EV_SYN, SYN_REPORT, 0);
                } else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_RIGHT) {
                    ev_push(fd_mouse, EV_KEY, BTN_RIGHT, 0);
                    ev_push(fd_mouse, EV_SYN, SYN_REPORT, 0);
                } else if (e.type == SDL_MOUSEWHEEL) {
                    if (e.wheel.y != 0) {
                        ev_push(fd_mouse, EV_REL, REL_WHEEL, e.wheel.y);
                        ev_push(fd_mouse, EV_SYN, SYN_REPORT, 0);
                    }
                } else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
                    uint16_t kc = sdl_to_linux_key(e.key.keysym.scancode);
                    if (kc && !e.key.repeat) {
                        ev_push(fd_kbd, EV_KEY, kc, e.type == SDL_KEYDOWN ? 1 : 0);
                        ev_push(fd_kbd, EV_SYN, SYN_REPORT, 0);
                    }
                }
            }
        }

        u64 t = now_ns();
        if (t - last_vsync >= period_ns) {
            last_vsync = t;
            std::lock_guard<std::mutex> lk(g_disp_mu);
            if (g_disp_fd >= 0) {
                DMsg v{}; v.type = D_VSYNC; v.seq = t;
                send_msg(g_disp_fd, v, D_HEAD);
            }
        }

        if (g_dirty.exchange(false, std::memory_order_acq_rel)) {
            if (use_sdl && tex) {
                std::lock_guard<std::mutex> lk(g_fb_mu);
                SDL_UpdateTexture(tex, nullptr, g_fb.data(), g_sw * 4);
                SDL_RenderClear(ren);
                SDL_RenderCopy(ren, tex, nullptr, nullptr);
                SDL_RenderPresent(ren);
            }
            u64 f = g_frames.load();
            static const bool dump_all = (getenv("MSH_DUMP_FRAME") != nullptr);
            if (f == 1 || (dump_all && (f <= 3 || (f != saved_frames && t - last_shot >= 2000000000ull)))) {
                save_ppm(shot);
                saved_frames = f;
                last_shot = t;
                fprintf(stderr, "[mshdisp] frame #%llu presented & saved to %s\n", (unsigned long long)f, shot);
            }
        }
        if (g_snap.exchange(false, std::memory_order_acq_rel)) {
            save_ppm(shot);
            fprintf(stderr, "[mshdisp] SIGUSR1 snapshot saved to %s (frame #%llu)\n", shot, (unsigned long long)g_frames.load());
        }
        usleep(1000);
    }

    if (fd_touch >= 0) close(fd_touch);
    if (fd_kbd >= 0) close(fd_kbd);
    if (fd_mouse >= 0) close(fd_mouse);
    if (tex) SDL_DestroyTexture(tex);
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    if (use_sdl) SDL_Quit();
    unlink(MSHDISP_HOST);
    return 0;
}
