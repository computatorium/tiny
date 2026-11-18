#include "im.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

int im_threads;
static _Thread_local int worker_threads;

int nthreads(void) {
  if (worker_threads)
    return worker_threads;
  if (im_threads < 1) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    im_threads = (int)si.dwNumberOfProcessors;
#else
    im_threads = (int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
    if (im_threads < 1)
      im_threads = 1;
  }
  return im_threads > 64 ? 64 : im_threads;
}

typedef struct {
  void (*fn)(void *, int, int);
  void *ctx;
  int n, chunk;
  atomic_uint next;
} job;
typedef struct {
  job *j;
  int threads;
} worker;
static void work(worker *w) {
  job *j = w->j;
  int was = worker_threads;
  worker_threads = w->threads;
  for (unsigned i;
       (i = atomic_fetch_add_explicit(&j->next, (unsigned)j->chunk, memory_order_relaxed)) < (unsigned)j->n;) {
    int count = j->n - (int)i;
    j->fn(j->ctx, (int)i, (int)i + (count < j->chunk ? count : j->chunk));
  }
  worker_threads = was;
}
#ifdef _WIN32
static DWORD WINAPI worker_main(void *j) {
  work(j);
  return 0;
}
#else
static void *worker_main(void *j) {
  work(j);
  return NULL;
}
#endif

static void parallel(int n, void (*fn)(void *, int, int), void *ctx, int jobs) {
  int total = nthreads(), t = total < n ? total : n;
  if (t <= 1) {
    if (n > 0)
      fn(ctx, 0, n);
    return;
  }
  int chunk = jobs ? 1 : n / (t * 8);
  job j = {fn, ctx, n, chunk < 1 ? 1 : chunk, 0};
  worker workers[64];
  for (int i = 0; i < t; i++)
    workers[i] = (worker){&j, jobs ? total / t + (i < total % t) : 1};
#ifdef _WIN32
  HANDLE th[64];
  int k = 0;
  for (int i = 1; i < t; i++)
    if ((th[k] = CreateThread(NULL, 0, worker_main, &workers[i], 0, NULL)))
      k++;
  work(&workers[0]);
  if (k)
    WaitForMultipleObjects((DWORD)k, th, TRUE, INFINITE);
  for (int i = 0; i < k; i++)
    CloseHandle(th[i]);
#else
  pthread_t th[64];
  int k = 0;
  for (int i = 1; i < t; i++)
    if (!pthread_create(&th[k], NULL, worker_main, &workers[i]))
      k++;
  work(&workers[0]);
  for (int i = 0; i < k; i++)
    pthread_join(th[i], NULL);
#endif
}

void par(int n, void (*fn)(void *, int, int), void *ctx) { parallel(n, fn, ctx, 0); }

void par_jobs(int n, void (*fn)(void *, int, int), void *ctx) { parallel(n, fn, ctx, 1); }

// Each Lanczos-3 pass filters one axis in premultiplied color and widens its support when shrinking.
typedef struct {
  int *lo, taps;
  float *w;
} filt;
static double sinc(double x) {
  x *= 3.14159265358979323846;
  return x == 0 ? 1 : sin(x) / x;
}
typedef struct {
  int src, taps;
  double scale, fs;
} kernel;

static kernel lanczos(int src, int64_t full) {
  double scale = (double)src / (double)full, fs = fmax(scale, 1);
  return (kernel){src, (int)fmin(src, ceil(3 * fs) * 2 + 1), scale, fs};
}

static int weights(kernel f, int64_t pos, float *w, int *first) {
  double c = ((double)pos + .5) * f.scale, radius = 3 * f.fs, sum = 0;
  int lo = (int)fmax(0, floor(c - radius)), hi = (int)fmin(f.src, ceil(c + radius));
  int n = hi - lo < f.taps ? hi - lo : f.taps;
  for (int i = 0; i < n; i++) {
    double x = fabs((lo + i + .5 - c) / f.fs);
    sum += w[i] = (float)(x < 3 ? sinc(x) * sinc(x / 3) : 0);
  }
  for (int i = 0; i < n; i++)
    w[i] = (float)(w[i] / sum);
  *first = lo;
  return n;
}

static filt make_filter(int src, int64_t full, int64_t start, int dst) {
  kernel k = lanczos(src, full);
  filt f = {NULL, k.taps, NULL};
  if ((size_t)dst > SIZE_MAX / sizeof(float) / k.taps)
    return f;
  f.lo = malloc(sizeof(int) * (size_t)dst);
  f.w = calloc((size_t)dst * k.taps, sizeof(float));
  if (!f.lo || !f.w) {
    free(f.lo), free(f.w);
    return (filt){0};
  }
  for (int i = 0; i < dst; i++)
    weights(k, start + i, f.w + (size_t)i * k.taps, &f.lo[i]);
  return f;
}

typedef struct {
  const img *src;
  float *tmp;
  uint8_t *dst;
  filt fx, fy;
  int w, h, transpose, x0, y0, cols;
  atomic_int failed;
} rsz;
static inline float filter_add(float sample, float weight, float total) {
#ifdef FP_FAST_FMAF
  return fmaf(sample, weight, total);
#else
  return sample * weight + total;
#endif
}
static void hpass(void *c, int y0, int y1) {
  rsz *r = c;
  int sw = r->transpose ? r->src->h : r->src->w;
  float *row = malloc(sizeof(float) * 4 * (size_t)r->cols);
  if (!row) {
    atomic_store(&r->failed, 1);
    return;
  }
  size_t step = r->transpose ? (size_t)r->src->w * 4 : 4;
  for (int y = y0; y < y1; y++) {
    const uint8_t *s = r->src->p + (size_t)(r->y0 + y) * (r->transpose ? 1 : sw) * 4 + (size_t)r->x0 * step;
    for (int x = 0; x < r->cols; x++) {
      const uint8_t *p = s + (size_t)x * step;
      float a = p[3] * (1 / 255.f);
      row[4 * x] = p[0] * a, row[4 * x + 1] = p[1] * a, row[4 * x + 2] = p[2] * a, row[4 * x + 3] = p[3];
    }
    float *o = r->tmp + (size_t)y * r->w * 4;
    for (int x = 0; x < r->w; x++, o += 4) {
      const float *w = r->fx.w + (size_t)x * r->fx.taps, *p = row + 4 * (r->fx.lo[x] - r->x0);
      int n = sw - r->fx.lo[x] < r->fx.taps ? sw - r->fx.lo[x] : r->fx.taps;
      float a0 = 0, a1 = 0, a2 = 0, a3 = 0;
      for (int k = 0; k < n; k++, p += 4) {
        a0 = filter_add(p[0], w[k], a0), a1 = filter_add(p[1], w[k], a1);
        a2 = filter_add(p[2], w[k], a2), a3 = filter_add(p[3], w[k], a3);
      }
      o[0] = a0, o[1] = a1, o[2] = a2, o[3] = a3;
    }
  }
  free(row);
}
static uint8_t clamp8(float v) { return v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)(v + .5f); }
static void store_rgba(uint8_t *dst, const float *v) {
  float scale = v[3] > .5f ? 255 / v[3] : 0;
  dst[0] = clamp8(v[0] * scale), dst[1] = clamp8(v[1] * scale);
  dst[2] = clamp8(v[2] * scale), dst[3] = clamp8(v[3]);
}

static int shrink_line(const img *im, img *out, int64_t full, int64_t start) {
  kernel k = lanczos(im->w == 1 ? im->h : im->w, full);
  float *w = malloc(sizeof(float) * (size_t)k.taps);
  if (!w)
    return -1;
  int length = out->w == 1 ? out->h : out->w;
  for (int i = 0; i < length; i++) {
    int first;
    int n = weights(k, start + i, w, &first);
    const uint8_t *p = im->p + (size_t)first * 4;
    float acc[4] = {0};
    for (int j = 0; j < n; j++, p += 4) {
      float a = p[3] * (1 / 255.f);
      for (int c = 0; c < 3; c++)
        acc[c] = filter_add(p[c] * a, w[j], acc[c]);
      acc[3] = filter_add(p[3], w[j], acc[3]);
    }
    store_rgba(out->p + 4 * (size_t)i, acc);
  }
  free(w);
  return 0;
}

static void vpass(void *c, int y0, int y1) {
  rsz *r = c;
  int n4 = r->w * 4, sh = r->transpose ? r->src->w : r->src->h;
  float *acc = malloc(sizeof(float) * (size_t)n4);
  if (!acc) {
    atomic_store(&r->failed, 1);
    return;
  }
  for (int y = y0; y < y1; y++) {
    memset(acc, 0, sizeof(float) * n4);
    const float *w = r->fy.w + (size_t)y * r->fy.taps;
    int lo = r->fy.lo[y], n = sh - lo < r->fy.taps ? sh - lo : r->fy.taps;
    for (int k = 0; k < n; k++) {
      const float *s = r->tmp + (size_t)(lo + k - r->y0) * n4;
      float wk = w[k];
      if (wk != 0)
        for (int i = 0; i < n4; i++)
          acc[i] += s[i] * wk;
    }
    uint8_t *d = r->dst + (size_t)y * (r->transpose ? 4 : n4);
    size_t step = r->transpose ? (size_t)r->h * 4 : 4;
    for (int i = 0; i < n4; i += 4)
      store_rgba(d + (size_t)(i / 4) * step, acc + i);
  }
  free(acc);
}
int im_resize_region(img *im, int64_t full_w, int64_t full_h, int64_t x, int64_t y, int w, int h) {
  if (!img_size_ok(w, h) || full_w < w || full_h < h || x < 0 || x > full_w - w || y < 0 || y > full_h - h)
    return -1;
  if (full_w == im->w && full_h == im->h)
    return w == im->w && h == im->h ? 0 : im_crop(im, (int)x, (int)y, w, h);
  // Shrinking first bounds the intermediate buffer for images with extreme aspect ratios.
  int tr = full_w <= INT32_MAX && full_h <= INT32_MAX ? (uint64_t)full_w * im->h > (uint64_t)full_h * im->w
                                                      : (long double)full_w * im->h > (long double)full_h * im->w;
  int sw = tr ? im->h : im->w, sh = tr ? im->w : im->h, dw = tr ? h : w, dh = tr ? w : h;
  img out;
  if (img_alloc(&out, w, h))
    return -1;
  if ((im->w == 1 && full_w == 1 && full_h < im->h) || (im->h == 1 && full_h == 1 && full_w < im->w)) {
    if (shrink_line(im, &out, tr ? full_h : full_w, tr ? y : x)) {
      free(out.p);
      return -1;
    }
    free(im->p);
    *im = out;
    return 0;
  }
  rsz r = {im,
           NULL,
           out.p,
           make_filter(sw, tr ? full_h : full_w, tr ? y : x, dw),
           make_filter(sh, tr ? full_w : full_h, tr ? x : y, dh),
           dw,
           dh,
           tr,
           0,
           0,
           0,
           0};
  int bad = !r.fx.w || !r.fy.w;
  int rows = 0;
  if (!bad) {
    r.x0 = r.fx.lo[0], r.y0 = r.fy.lo[0];
    int x1 = r.fx.lo[dw - 1] + r.fx.taps, y1 = r.fy.lo[dh - 1] + r.fy.taps;
    r.cols = (x1 < sw ? x1 : sw) - r.x0;
    rows = (y1 < sh ? y1 : sh) - r.y0;
    if ((size_t)dw <= SIZE_MAX / sizeof(float) / 4 / rows)
      r.tmp = malloc(sizeof(float) * 4 * (size_t)dw * rows);
    bad = !r.tmp;
  }
  if (!bad) {
    if ((uint64_t)rows * (r.cols + (uint64_t)dw * r.fx.taps) < (1u << 17))
      hpass(&r, 0, rows);
    else
      par(rows, hpass, &r);
    if (!atomic_load(&r.failed)) {
      if ((uint64_t)dh * dw * r.fy.taps < (1u << 17))
        vpass(&r, 0, dh);
      else
        par(dh, vpass, &r);
    }
    bad = atomic_load(&r.failed);
  }
  free(r.tmp), free(r.fx.lo), free(r.fx.w), free(r.fy.lo), free(r.fy.w);
  if (bad) {
    free(out.p);
    return -1;
  }
  free(im->p);
  *im = out;
  return 0;
}

int im_resize(img *im, int w, int h) { return im_resize_region(im, w, h, 0, 0, w, h); }

static int crop(const img *src, img *dst, int x, int y, int w, int h) {
  if (w < 1 || h < 1 || x >= src->w || y >= src->h)
    return -1;
  int64_t right = (int64_t)x + w, bottom = (int64_t)y + h;
  if (x < 0)
    x = 0;
  if (y < 0)
    y = 0;
  if (right <= x || bottom <= y)
    return -1;
  w = (int)(right > src->w ? src->w - x : right - x);
  h = (int)(bottom > src->h ? src->h - y : bottom - y);
  img out = {w, h, src->p};
  if (src != dst && img_alloc(&out, w, h))
    return -1;
  size_t row = (size_t)w * 4;
  for (int r = 0; r < h; r++)
    memmove(out.p + (size_t)r * row, src->p + ((size_t)(y + r) * src->w + x) * 4, row);
  *dst = out;
  return 0;
}

int im_crop(img *im, int x, int y, int w, int h) { return crop(im, im, x, y, w, h); }

int im_crop_copy(const img *src, img *dst, int x, int y, int w, int h) { return crop(src, dst, x, y, w, h); }

int im_rotate90_copy(const img *src, img *dst, int clockwise) {
  img out;
  if (img_alloc(&out, src->h, src->w))
    return -1;
  int w = src->w, h = src->h;
  // Blocking keeps source and transposed destination pixels in cache.
  for (int y0 = 0; y0 < h; y0 += 32)
    for (int x0 = 0; x0 < w; x0 += 32)
      for (int y = y0; y < y0 + 32 && y < h; y++)
        for (int x = x0; x < x0 + 32 && x < w; x++) {
          size_t to = clockwise ? (size_t)x * h + (h - 1 - y) : (size_t)(w - 1 - x) * h + y;
          memcpy(out.p + to * 4, src->p + ((size_t)y * w + x) * 4, 4);
        }
  *dst = out;
  return 0;
}

int im_rotate(img *im, int deg) {
  deg = ((deg % 360) + 360) % 360;
  if (deg == 180) {
    im_flip(im, 0);
    im_flip(im, 1);
  }
  if (deg != 90 && deg != 270)
    return deg % 90 ? -1 : 0;
  img o;
  if (im_rotate90_copy(im, &o, deg == 90))
    return -1;
  free(im->p);
  *im = o;
  return 0;
}

void im_flip(img *im, int vertical) {
  uint32_t *p = (uint32_t *)im->p;
  size_t W = (size_t)im->w;
  if (vertical) {
    for (int y = 0; y < im->h / 2; y++) {
      uint32_t *a = p + y * W, *b = p + (im->h - 1 - y) * W;
      for (size_t x = 0; x < W; x++) {
        uint32_t t = a[x];
        a[x] = b[x];
        b[x] = t;
      }
    }
  } else {
    for (int y = 0; y < im->h; y++) {
      uint32_t *row = p + y * W;
      for (size_t x = 0; x < W / 2; x++) {
        uint32_t t = row[x];
        row[x] = row[W - 1 - x];
        row[W - 1 - x] = t;
      }
    }
  }
}

void im_gray(img *im) {
  uint8_t *p = im->p;
  for (size_t i = 0, n = (size_t)im->w * im->h * 4; i < n; i += 4)
    p[i] = p[i + 1] = p[i + 2] = im_luma(p + i);
}

void im_adjust(img *im, double bright, double contrast, double gamma) {
  uint8_t lut[256];
  for (int i = 0; i < 256; i++) {
    double v = i / 255.;
    if (gamma > 0 && gamma != 1)
      v = pow(v, 1 / gamma);
    v = (v - .5) * (1 + contrast / 100) + .5 + bright / 100;
    lut[i] = clamp8((float)(v * 255));
  }
  uint8_t *p = im->p;
  for (size_t i = 0, n = (size_t)im->w * im->h * 4; i < n; i += 4)
    p[i] = lut[p[i]], p[i + 1] = lut[p[i + 1]], p[i + 2] = lut[p[i + 2]];
}

void im_unpremultiply(img *im) {
  uint8_t *p = im->p;
  for (size_t i = 0, n = (size_t)im->w * im->h * 4; i < n; i += 4) {
    unsigned a = p[i + 3];
    if (a && a < 255)
      for (int c = 0; c < 3; c++) {
        unsigned v = (p[i + c] * 255u + a / 2) / a;
        p[i + c] = (uint8_t)(v > 255 ? 255 : v);
      }
  }
}

// Include alpha in PSNR if either image has transparency.
double im_psnr(const img *a, const img *b, int *maxdiff) {
  int nc = img_channels(a) % 2 == 0 || img_channels(b) % 2 == 0 ? 4 : 3, mx = 0;
  double se = 0;
  size_t n = (size_t)a->w * a->h;
  for (size_t i = 0; i < n * 4; i += 4)
    for (int c = 0; c < nc; c++) {
      int d = abs(a->p[i + c] - b->p[i + c]);
      se += d * d;
      if (d > mx)
        mx = d;
    }
  if (maxdiff)
    *maxdiff = mx;
  return se == 0 ? INFINITY : 10 * log10(255. * 255 * n * nc / se);
}
