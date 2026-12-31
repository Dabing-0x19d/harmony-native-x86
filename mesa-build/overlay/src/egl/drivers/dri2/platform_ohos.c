/*
 * EGL on HarmonyOS, for swrast (softpipe) on x86_64 msh.
 * Windows flush directly into OHNativeWindow BufferHandle memfds.
 * Buffers of the system become EGL images via memfd mmap import.
 *
 * SPDX-License-Identifier: MIT
 */
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "drm-uapi/drm_fourcc.h"
#include "util/format/u_format.h"
#include "dri_util.h"
#include "egl_dri2.h"
#include "eglglobals.h"
#include "loader.h"

#define EGL_NATIVE_BUFFER_OHOS_ 0x34E1
#define EGL_NATIVE_BUFFER_ANDROID_ 0x3140
enum { OH_GET_BUFFER_GEOMETRY = 1, OH_SET_FORMAT = 3 };

struct oh_handle { /* HarmonyOS' BufferHandle */
   int fd, width, stride, height, size, format;
   uint64_t usage;
   void *virt;
   uint64_t phys;
};

struct oh_region {
   struct { int32_t x, y; uint32_t w, h; } *rects;
   int32_t rectNumber;
};

static struct {
   int32_t (*opt)(void *window, int code, ...);
   struct oh_handle *(*handle)(void *buffer);
   int32_t (*ref)(void *obj), (*unref)(void *obj);
   int32_t (*req)(void *window, void **buffer, int *fenceFd);
   int32_t (*flush)(void *window, void *buffer, int fenceFd, struct oh_region region);
} oh;

static bool
oh_load(void)
{
   static int state; /* 1: there, 2: not there */
   if (!p_atomic_read(&state)) {
      void *l = dlopen("libnative_window.so", RTLD_NOW | RTLD_LOCAL);
      if (!l)
         l = dlopen("libsurface.z.so", RTLD_NOW | RTLD_LOCAL);
      if (l) {
         oh.opt = dlsym(l, "OH_NativeWindow_NativeWindowHandleOpt");
         oh.handle = dlsym(l, "OH_NativeWindow_GetBufferHandleFromNative");
         oh.ref = dlsym(l, "OH_NativeWindow_NativeObjectReference");
         oh.unref = dlsym(l, "OH_NativeWindow_NativeObjectUnreference");
         oh.req = dlsym(l, "OH_NativeWindow_NativeWindowRequestBuffer");
         oh.flush = dlsym(l, "OH_NativeWindow_NativeWindowFlushBuffer");
      }
      p_atomic_set(&state, oh.opt && oh.handle && oh.ref && oh.unref && oh.req && oh.flush ? 1 : 2);
   }
   return p_atomic_read(&state) == 1;
}

/* HarmonyOS' picture formats */
static const struct {
   int oh;
   enum pipe_format pipe;
   uint32_t fourcc;
} formats[] = {
   {12, PIPE_FORMAT_R8G8B8A8_UNORM, DRM_FORMAT_ABGR8888},
   {11, PIPE_FORMAT_R8G8B8X8_UNORM, DRM_FORMAT_XBGR8888},
   {3, PIPE_FORMAT_B5G6R5_UNORM, DRM_FORMAT_RGB565},
   {35, PIPE_FORMAT_R10G10B10A2_UNORM, DRM_FORMAT_ABGR2101010},
   {40, PIPE_FORMAT_R16G16B16A16_FLOAT, DRM_FORMAT_ABGR16161616F},
   {20, PIPE_FORMAT_B8G8R8A8_UNORM, DRM_FORMAT_ARGB8888},
   {19, PIPE_FORMAT_B8G8R8X8_UNORM, DRM_FORMAT_XRGB8888},
   {24, PIPE_FORMAT_NONE, DRM_FORMAT_NV12},
   {25, PIPE_FORMAT_NONE, DRM_FORMAT_NV21},
   {36, PIPE_FORMAT_NONE, DRM_FORMAT_P010},
};

static void
ohos_window_size(void *window, int *w, int *h)
{
   int32_t ow = 0, oh_ = 0;
   if (!oh.opt(window, OH_GET_BUFFER_GEOMETRY, &oh_, &ow) && ow > 0 && oh_ > 0) {
      *w = ow;
      *h = oh_;
   }
}

static struct _egl_surface *
ohos_create_surface(struct _egl_display *disp, EGLint type, struct _egl_config *conf, void *window, const EGLint *attrib_list)
{
   struct dri2_egl_display *dri2_dpy = dri2_egl_display(disp);
   struct dri2_egl_surface *dri2_surf = calloc(1, sizeof *dri2_surf);
   const struct dri_config *config;

   if (!dri2_surf) {
      _eglError(EGL_BAD_ALLOC, "ohos_create_surface");
      return NULL;
   }
   if (!dri2_init_surface(&dri2_surf->base, disp, type, conf, attrib_list, false, window))
      goto fail;
   config = dri2_get_dri_config(dri2_egl_config(conf), type, dri2_surf->base.GLColorspace);
   if (!config) {
      _eglError(EGL_BAD_MATCH, "Unsupported surfacetype/colorspace configuration");
      goto fail;
   }
   dri2_surf->visual = dri2_image_format_for_pbuffer_config(dri2_dpy, config);
   if (dri2_surf->visual == PIPE_FORMAT_NONE)
      goto fail;
   if (type == EGL_WINDOW_BIT) {
      if (!window || !oh_load()) {
         _eglError(EGL_BAD_NATIVE_WINDOW, "ohos_create_surface");
         goto fail;
      }
      oh.ref(window);
      oh.opt(window, OH_SET_FORMAT, (int32_t)conf->NativeVisualID);
      ohos_window_size(window, &dri2_surf->base.Width, &dri2_surf->base.Height);
      if (dri2_surf->base.Width <= 0) dri2_surf->base.Width = 1;
      if (dri2_surf->base.Height <= 0) dri2_surf->base.Height = 1;
   }
   if (!dri2_create_drawable(dri2_dpy, config, dri2_surf, dri2_surf)) {
      if (type == EGL_WINDOW_BIT)
         oh.unref(window);
      goto fail;
   }
   return &dri2_surf->base;
fail:
   free(dri2_surf);
   return NULL;
}

static struct _egl_surface *
ohos_create_window_surface(struct _egl_display *disp, struct _egl_config *conf, void *window, const EGLint *attrib_list)
{
   struct _egl_surface *s = ohos_create_surface(disp, EGL_WINDOW_BIT, conf, window, attrib_list);
   if (s)
      s->SwapInterval = 1;
   return s;
}

static struct _egl_surface *
ohos_create_pbuffer_surface(struct _egl_display *disp, struct _egl_config *conf, const EGLint *attrib_list)
{
   return ohos_create_surface(disp, EGL_PBUFFER_BIT, conf, NULL, attrib_list);
}

static EGLBoolean
ohos_destroy_surface(struct _egl_display *disp, struct _egl_surface *surf)
{
   struct dri2_egl_surface *dri2_surf = dri2_egl_surface(surf);

   driDestroyDrawable(dri2_surf->dri_drawable);
   if (surf->Type == EGL_WINDOW_BIT)
      oh.unref(surf->NativeSurface);
   dri2_fini_surface(surf);
   free(dri2_surf);
   return EGL_TRUE;
}

static EGLBoolean
ohos_swap_interval(struct _egl_display *disp, struct _egl_surface *surf, EGLint interval)
{
   (void)disp;
   if (surf) surf->SwapInterval = interval;
   return EGL_TRUE;
}

static EGLBoolean
ohos_swap_buffers(struct _egl_display *disp, struct _egl_surface *draw, const EGLint *rects, EGLint n)
{
   struct dri2_egl_surface *dri2_surf = dri2_egl_surface(draw);

   if (draw->Type != EGL_WINDOW_BIT)
      return EGL_TRUE;
   driSwapBuffers(dri2_surf->dri_drawable, n, rects);
   ohos_window_size(draw->NativeSurface, &draw->Width, &draw->Height);
   return EGL_TRUE;
}

static EGLint
ohos_query_buffer_age(struct _egl_display *disp, struct _egl_surface *surf)
{
   (void)disp;
   return driSWRastQueryBufferAge(dri2_egl_surface(surf)->dri_drawable);
}

static EGLBoolean
ohos_query_surface(struct _egl_display *disp, struct _egl_surface *surf, EGLint attribute, EGLint *value)
{
   if (surf->Type == EGL_WINDOW_BIT && (attribute == EGL_WIDTH || attribute == EGL_HEIGHT))
      ohos_window_size(surf->NativeSurface, &surf->Width, &surf->Height);
   return _eglQuerySurface(disp, surf, attribute, value);
}

static struct _egl_image *
ohos_create_image(struct _egl_display *disp, struct _egl_context *ctx, EGLenum target, EGLClientBuffer buffer, const EGLint *attr_list)
{
   struct dri2_egl_display *dri2_dpy = dri2_egl_display(disp);

   if (target != EGL_NATIVE_BUFFER_OHOS_ && target != EGL_NATIVE_BUFFER_ANDROID_)
      return dri2_create_image_khr(disp, ctx, target, buffer, attr_list);

   struct oh_handle *h = buffer && oh_load() ? oh.handle(buffer) : NULL;
   if (!h || h->fd < 0) {
      _eglError(EGL_BAD_PARAMETER, "eglCreateImage: no buffer");
      return NULL;
   }
   uint32_t fourcc = 0;
   for (unsigned i = 0; i < ARRAY_SIZE(formats); i++)
      if (formats[i].oh == h->format)
         fourcc = formats[i].fourcc;
   if (!fourcc) {
      _eglError(EGL_BAD_PARAMETER, "eglCreateImage: format");
      return NULL;
   }
   bool yuv = fourcc == DRM_FORMAT_NV12 || fourcc == DRM_FORMAT_NV21 || fourcc == DRM_FORMAT_P010;
   int fds[2] = {h->fd, h->fd}, strides[2] = {h->stride, h->stride}, offsets[2] = {0, h->stride * ((h->height + 1) & ~1)};
   unsigned error = 0;
   struct dri_image *img = dri2_from_dma_bufs(dri2_dpy->dri_screen_render_gpu, h->width, h->height, fourcc, DRM_FORMAT_MOD_LINEAR, fds, yuv ? 2 : 1, strides, offsets,
                                              yuv ? __DRI_YUV_COLOR_SPACE_ITU_REC709 : __DRI_YUV_COLOR_SPACE_UNDEFINED, yuv ? __DRI_YUV_NARROW_RANGE : __DRI_YUV_RANGE_UNDEFINED,
                                              __DRI_YUV_CHROMA_SITING_UNDEFINED, __DRI_YUV_CHROMA_SITING_UNDEFINED, 0, &error, buffer);
   if (!img) {
      _eglError(EGL_BAD_ALLOC, "eglCreateImage: import");
      return NULL;
   }
   return dri2_create_image_from_dri(disp, img);
}

static const struct dri2_egl_display_vtbl ohos_vtbl = {
   .create_window_surface = ohos_create_window_surface,
   .create_pbuffer_surface = ohos_create_pbuffer_surface,
   .destroy_surface = ohos_destroy_surface,
   .create_image = ohos_create_image,
   .swap_interval = ohos_swap_interval,
   .swap_buffers = ohos_swap_buffers,
   .query_buffer_age = ohos_query_buffer_age,
   .query_surface = ohos_query_surface,
};

static void
ohos_swrast_get_drawable_info(struct dri_drawable *draw, int *x, int *y, int *w, int *h, void *loaderPrivate)
{
   struct dri2_egl_surface *dri2_surf = loaderPrivate;
   (void)draw;
   if (dri2_surf->base.Type == EGL_WINDOW_BIT)
      ohos_window_size(dri2_surf->base.NativeSurface, &dri2_surf->base.Width, &dri2_surf->base.Height);
   *x = 0;
   *y = 0;
   *w = dri2_surf->base.Width > 0 ? dri2_surf->base.Width : 1;
   *h = dri2_surf->base.Height > 0 ? dri2_surf->base.Height : 1;
}

static void
ohos_swrast_put_image2(struct dri_drawable *draw, int op, int x, int y, int w, int h, int stride, char *data, void *loaderPrivate)
{
   struct dri2_egl_surface *dri2_surf = loaderPrivate;
   (void)draw; (void)op; (void)x; (void)y;
   if (dri2_surf->base.Type != EGL_WINDOW_BIT || !data || !oh_load())
      return;
   void *win = dri2_surf->base.NativeSurface;
   void *buf = NULL;
   int fence = -1;
   if (oh.req(win, &buf, &fence) != 0 || !buf)
      return;
   if (fence >= 0)
      close(fence);
   struct oh_handle *bh = oh.handle(buf);
   if (bh && bh->fd >= 0 && bh->size > 0) {
      void *dst = mmap(NULL, bh->size, PROT_READ | PROT_WRITE, MAP_SHARED, bh->fd, 0);
      if (dst != MAP_FAILED) {
         int bpp = (int)util_format_get_blocksize(dri2_surf->visual);
         if (bpp <= 0) bpp = 4;
         int copy_h = h < bh->height ? h : bh->height;
         int copy_w = w < bh->width ? w : bh->width;
         int row_bytes = copy_w * bpp;
         if (row_bytes > bh->stride) row_bytes = bh->stride;
         if (row_bytes > stride) row_bytes = stride;
         const uint8_t *src = (const uint8_t *)data;
         uint8_t *out = (uint8_t *)dst;
         for (int r = 0; r < copy_h; r++)
            memcpy(out + (size_t)r * (size_t)bh->stride, src + (size_t)r * (size_t)stride, (size_t)row_bytes);
         munmap(dst, bh->size);
      }
   }
   struct oh_region reg = { NULL, 0 };
   oh.flush(win, buf, -1, reg);
}

static void
ohos_swrast_put_image(struct dri_drawable *draw, int op, int x, int y, int w, int h, char *data, void *loaderPrivate)
{
   struct dri2_egl_surface *dri2_surf = loaderPrivate;
   int bpp = (int)util_format_get_blocksize(dri2_surf->visual);
   if (bpp <= 0) bpp = 4;
   ohos_swrast_put_image2(draw, op, x, y, w, h, w * bpp, data, loaderPrivate);
}

static void
ohos_swrast_get_image(struct dri_drawable *draw, int x, int y, int w, int h, char *data, void *loaderPrivate)
{
   struct dri2_egl_surface *dri2_surf = loaderPrivate;
   (void)draw; (void)x; (void)y;
   if (!data || w <= 0 || h <= 0) return;
   int bpp = (int)util_format_get_blocksize(dri2_surf->visual);
   if (bpp <= 0) bpp = 4;
   memset(data, 0, (size_t)w * (size_t)h * (size_t)bpp);
}

static const __DRIswrastLoaderExtension ohos_swrast_loader = {
   .getDrawableInfo = ohos_swrast_get_drawable_info,
   .putImage = ohos_swrast_put_image,
   .putImage2 = ohos_swrast_put_image2,
   .getImage = ohos_swrast_get_image,
};

static const struct dri_loader_funcs ohos_loader_funcs = {
   .image_lookup = &image_lookup_extension,
   .swrast = &ohos_swrast_loader,
};

EGLBoolean
dri2_initialize_ohos(struct _egl_display *disp)
{
   struct dri2_egl_display *dri2_dpy = dri2_egl_display(disp);

   dri2_dpy->fd_render_gpu = dri2_dpy->fd_display_gpu = -1;
   dri2_dpy->driver_name = strdup("swrast");
   dri2_dpy->kopper = false;
   dri2_dpy->swrast = true;
   dri2_dpy->swrast_not_kms = true;
   dri2_dpy->loader_funcs = &ohos_loader_funcs;
   disp->Device = _eglFindDevice(-1, true);
   if (!dri2_dpy->driver_name || !dri2_create_screen(disp))
      return _eglError(EGL_NOT_INITIALIZED, "swrast");

   dri2_setup_screen(disp);
   dri2_setup_swap_interval(disp, 1);
   disp->Extensions.EXT_buffer_age = EGL_TRUE;
   disp->Extensions.EXT_swap_buffers_with_damage = EGL_TRUE;
   disp->Extensions.KHR_image = EGL_TRUE;
   disp->Extensions.KHR_image_base = EGL_TRUE;
   disp->Extensions.ANDROID_recordable = EGL_TRUE;
   disp->Extensions.ANDROID_framebuffer_target = EGL_TRUE;

   int n = 0;
   for (unsigned f = 0; f < ARRAY_SIZE(formats); f++) {
      if (formats[f].pipe == PIPE_FORMAT_NONE)
         continue;
      for (unsigned i = 0; dri2_dpy->driver_configs[i]; i++) {
         if (((struct gl_config *)dri2_dpy->driver_configs[i])->color_format != formats[f].pipe)
            continue;
         const EGLint attr_list[] = {
            EGL_NATIVE_VISUAL_ID, formats[f].oh,
            EGL_NATIVE_VISUAL_TYPE, formats[f].oh,
            EGL_RECORDABLE_ANDROID, EGL_TRUE,
            EGL_FRAMEBUFFER_TARGET_ANDROID, formats[f].oh == 12 || formats[f].oh == 11,
            EGL_NONE,
         };
         if (dri2_add_config(disp, dri2_dpy->driver_configs[i], EGL_WINDOW_BIT | EGL_PBUFFER_BIT, attr_list))
            n++;
      }
   }
   if (!n)
      return _eglError(EGL_NOT_INITIALIZED, "no configs");
   dri2_dpy->vtbl = &ohos_vtbl;
   return EGL_TRUE;
}

#define NO_CL __attribute__((visibility("default")))
NO_CL int clGetPlatformIDs(unsigned n, void **platforms, unsigned *count);
NO_CL int clGetDeviceIDs(void *platform, uint64_t type, unsigned n, void **devices, unsigned *count);

NO_CL int
clGetPlatformIDs(unsigned n, void **platforms, unsigned *count)
{
   if (count)
      *count = 0;
   return -1001;
}

NO_CL int
clGetDeviceIDs(void *platform, uint64_t type, unsigned n, void **devices, unsigned *count)
{
   if (count)
      *count = 0;
   return -1;
}
