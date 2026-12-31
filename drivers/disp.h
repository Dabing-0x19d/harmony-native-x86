#pragma once
typedef __UINT64_TYPE__ u64; typedef __INT64_TYPE__ i64_; typedef __UINT32_TYPE__ u32; typedef __UINT8_TYPE__ u8;
#define MSHDISP "/dev/unix/socket/mshdisp"
#define MSHDISP_HOST "/tmp/msh-x86-disp.sock"
enum { D_ALLOC=1, D_FREE, D_DISPLAY, D_SHOW, D_HELLO, D_VSYNC, D_DONE, D_AUDIO, D_VIDEO, D_POWER, D_CAMERA, D_MIC, D_PLAIN, D_VIBRATOR, D_LIGHT, D_SENSOR, D_WIFI, D_GPS };
enum { D_MAXL=12, D_META=8192 };
struct DLayer { u64 ino; int dst[4], crop[4]; float alpha; u32 fmt, flags, color; int fence; float over; u32 w, h, stride; };
struct DMsg { u32 type, n; u64 seq; int w, h, hz, dpi; u32 fmt, stride; u64 usage, size; DLayer l[D_MAXL]; };
#define D_HEAD (__builtin_offsetof(DMsg, l))
static inline u32 d_bpp(u32 f) {
    switch (f) {
        case 0: case 40: return 1;
        case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 14: case 15: case 16: case 17: case 18: case 21: case 30: case 31: case 32: case 33: case 41: return 2;
        case 13: return 3;
        case 39: return 8;
    }
    return 4;
}
static inline u32 d_row(u32 bytes, u32 bpp) { u32 a = bpp == 8 ? 512 : 64; return (bytes + a - 1) & ~(a - 1); }
static inline u32 d_tight(u32 bytes, u32 bpp) { u32 a = bpp == 8 ? 128 : 64; return (bytes + a - 1) & ~(a - 1); }
static inline bool d_plain(u64 usage) { return !(usage & (1u << 10)) && ((usage & 3) == 3 || ((usage & 1) && (usage & (1u << 8)) && !(usage & (1u << 6)))); }
static inline bool d_screen(u32 fmt, u64 usage) { (void)usage; return fmt == 3 || fmt == 11 || fmt == 12 || fmt == 19 || fmt == 20 || fmt == 34 || fmt == 39; }
