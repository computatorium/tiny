#if !defined(_WIN32) && !defined(__APPLE__)
#define _POSIX_C_SOURCE 200809L
#endif
#include "gallery.h"
#include "job.h"
#include "paint_font.h"
#include "theme.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

enum { THUMBNAIL_EDGE = 160, CACHE_COUNT = 32, MAX_VISIBLE = 24 };
enum { ORIGINAL_COUNT = 4, ORIGINAL_BYTES = 32 * 1024 * 1024 };

struct preview {
  int key;
  uint64_t used;
  img image;
};

struct original_slot {
  int key;
  uint64_t used;
  ViewOriginal original;
};

static struct {
  int first, count, visible, reveal, retry;
  int w, h, top, height, left, button, cell;
  double scale, scroll;
  uint64_t clock;
  size_t original_bytes;
  struct preview cache[CACHE_COUNT];
  struct original_slot originals[ORIGINAL_COUNT];
} gallery = {.reveal = -1};

struct preview_job {
  int index;
  img image;
  ViewOriginal original;
  char path[];
};

static ViewTask *decode;

static int clamp(int value, int low, int high) { return value < low ? low : value > high ? high : value; }

static int file_identity(const char *path, uint64_t identity[7]) {
#ifdef _WIN32
  HANDLE file = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (file == INVALID_HANDLE_VALUE)
    return 0;
  BY_HANDLE_FILE_INFORMATION info;
  FILE_BASIC_INFO basic;
  int ok = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
           !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
           GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof basic);
  CloseHandle(file);
  if (!ok)
    return 0;
  uint64_t fields[7] = {info.dwVolumeSerialNumber, (uint64_t)info.nFileIndexHigh << 32 | info.nFileIndexLow,
                        (uint64_t)info.nFileSizeHigh << 32 | info.nFileSizeLow, (uint64_t)basic.LastWriteTime.QuadPart,
                        (uint64_t)basic.ChangeTime.QuadPart};
#else
  struct stat st;
  if (stat(path, &st) || !S_ISREG(st.st_mode))
    return 0;
#ifdef __APPLE__
  struct timespec modified = st.st_mtimespec, changed = st.st_ctimespec;
#else
  struct timespec modified = st.st_mtim, changed = st.st_ctim;
#endif
  uint64_t fields[7] = {(uint64_t)st.st_dev,       (uint64_t)st.st_ino,        (uint64_t)st.st_size,
                        (uint64_t)modified.tv_sec, (uint64_t)modified.tv_nsec, (uint64_t)changed.tv_sec,
                        (uint64_t)changed.tv_nsec};
#endif
  memcpy(identity, fields, sizeof fields);
  return 1;
}

static uint64_t image_bytes(img image) { return (uint64_t)image.w * image.h * 4; }

int gallery_original_valid(const ViewOriginal *original, const char *path) {
  uint64_t identity[7];
  return original->image.p && file_identity(path, identity) && !memcmp(original->identity, identity, sizeof identity);
}

static img thumbnail(const img *source) {
  img out = {0};
  double scale = fmin(1, (double)THUMBNAIL_EDGE / (source->w > source->h ? source->w : source->h));
  int w = (int)fmax(1, round(scale * source->w)), h = (int)fmax(1, round(scale * source->h));
  if (img_alloc(&out, w, h))
    return (img){0};
  // Use alpha-weighted color from at most 16 samples per thumbnail pixel.
  int nx = clamp((source->w - 1) / w + 1, 1, 4), ny = clamp((source->h - 1) / h + 1, 1, 4);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      unsigned a = 0, rgb[3] = {0};
      for (int j = 0; j < ny; j++) {
        int sy = (int)(((int64_t)y * 2 * ny + 2 * j + 1) * source->h / (h * 2 * ny));
        for (int i = 0; i < nx; i++) {
          int sx = (int)(((int64_t)x * 2 * nx + 2 * i + 1) * source->w / (w * 2 * nx));
          const uint8_t *p = source->p + ((size_t)sy * source->w + sx) * 4;
          for (int c = 0; c < 3; c++)
            rgb[c] += p[c] * p[3];
          a += p[3];
        }
      }
      uint8_t *p = out.p + ((size_t)y * w + x) * 4;
      for (int c = 0; c < 3; c++)
        p[c] = a ? (rgb[c] + a / 2) / a : 0;
      p[3] = (a + nx * ny / 2) / (nx * ny);
    }
  }
  return out;
}

static void preview_worker(void *arg) {
  struct preview_job *job = arg;
  ViewOriginal original = {0};
  int stamped = file_identity(job->path, original.identity);
  img source = {0};
  if (im_load_preview(job->path, &source) >= 0) {
    job->image = thumbnail(&source);
    original.image = source;
    if (stamped && image_bytes(source) <= ORIGINAL_BYTES && gallery_original_valid(&original, job->path)) {
      job->original = original;
      return;
    }
  }
  free(source.p);
}

static void preview_dispose(void *arg) {
  struct preview_job *job = arg;
  free(job->image.p);
  free(job->original.image.p);
  free(job);
}

static int start_preview(const char *path, int index) {
  size_t length = strlen(path) + 1;
  struct preview_job *job = length <= SIZE_MAX - sizeof *job ? malloc(sizeof *job + length) : NULL;
  if (!job)
    return 0;
  *job = (struct preview_job){.index = index};
  memcpy(job->path, path, length);
  nthreads(); // Initialize the process-wide thread count on the UI thread.
  decode = view_task_start(job, preview_worker, preview_dispose);
  if (!decode)
    free(job);
  return decode != NULL;
}

static struct preview *cached(int index) {
  for (int i = 0; i < CACHE_COUNT; i++)
    if (gallery.cache[i].key == index + 1)
      return &gallery.cache[i];
  return NULL;
}

static void cache(int index, img image) {
  struct preview *slot = cached(index);
  if (!slot) {
    slot = gallery.cache;
    for (int i = 1; i < CACHE_COUNT; i++)
      if (gallery.cache[i].used < slot->used)
        slot = &gallery.cache[i];
  }
  free(slot->image.p);
  *slot = (struct preview){index + 1, ++gallery.clock, image};
}

static ViewOriginal remove_original(struct original_slot *slot) {
  ViewOriginal original = slot->original;
  gallery.original_bytes -= (size_t)image_bytes(original.image);
  *slot = (struct original_slot){0};
  return original;
}

static struct original_slot *find_original(int index) {
  for (int i = 0; i < ORIGINAL_COUNT; i++)
    if (gallery.originals[i].key == index + 1)
      return &gallery.originals[i];
  return NULL;
}

static struct original_slot *oldest_original(int occupied) {
  struct original_slot *oldest = NULL;
  for (int i = 0; i < ORIGINAL_COUNT; i++) {
    struct original_slot *slot = &gallery.originals[i];
    if ((!occupied || slot->key) && (!oldest || slot->used < oldest->used))
      oldest = slot;
  }
  return oldest;
}

static void cache_original(int index, ViewOriginal original) {
  struct original_slot *existing = find_original(index);
  if (existing)
    free(remove_original(existing).image.p);
  size_t bytes = (size_t)image_bytes(original.image);
  while (gallery.original_bytes > ORIGINAL_BYTES - bytes)
    free(remove_original(oldest_original(1)).image.p);
  struct original_slot *slot = oldest_original(0);
  if (slot->key)
    free(remove_original(slot).image.p);
  *slot = (struct original_slot){index + 1, ++gallery.clock, original};
  gallery.original_bytes += bytes;
}

static int collect_preview(void) {
  struct preview_job *job = view_task_take(&decode);
  if (!job)
    return 0;
  struct preview *existing = cached(job->index);
  if (!existing || !existing->image.p) {
    cache(job->index, job->image);
    job->image = (img){0};
  }
  if (job->original.image.p) {
    cache_original(job->index, job->original);
    job->original = (ViewOriginal){0};
  }
  preview_dispose(job);
  return 1;
}

ViewOriginal gallery_take_original(int index) {
  if (index < 0)
    return (ViewOriginal){0};
  gallery.retry |= collect_preview();
  struct original_slot *slot = find_original(index);
  return slot ? remove_original(slot) : (ViewOriginal){0};
}

void gallery_reveal(int index) { gallery.reveal = index; }

int gallery_layout(int w, int h, double scale, int count) {
  int height = (int)lround(96 * scale), button = (int)lround(23 * scale);
  gallery.w = w;
  gallery.h = h;
  gallery.height = gallery.visible = 0;
  if (count < 2 || h < 2 * height || w < 2 * button + (int)lround(44 * scale))
    return 0;
  gallery.button = button;
  gallery.cell = clamp((int)lround(108 * scale), 1, w - 2 * button);
  gallery.count = count;
  gallery.visible = clamp((w - 2 * button) / gallery.cell, 1, count < MAX_VISIBLE ? count : MAX_VISIBLE);
  gallery.height = height;
  gallery.top = h - height;
  gallery.left = (w - 2 * button - gallery.visible * gallery.cell) / 2;
  gallery.scale = scale;
  gallery.first = clamp(gallery.first, 0, count - gallery.visible);
  if (gallery.reveal >= 0) {
    if (gallery.reveal < gallery.first)
      gallery.first = gallery.reveal;
    else if (gallery.reveal - gallery.first >= gallery.visible)
      gallery.first = gallery.reveal - gallery.visible + 1;
    gallery.reveal = -1;
  }
  return height;
}

int gallery_over(double x, double y) {
  return gallery.height && x >= 0 && x < gallery.w && y >= gallery.top && y < gallery.h;
}

int gallery_hit(double x, double y) {
  if (!gallery_over(x, y) || x < gallery.left)
    return GALLERY_NONE;
  double p = x - gallery.left - gallery.button;
  if (p < 0)
    return GALLERY_PREVIOUS;
  int area = gallery.visible * gallery.cell;
  if (p < area)
    return gallery.first + (int)p / gallery.cell;
  return p < area + gallery.button ? GALLERY_NEXT : GALLERY_NONE;
}

void gallery_scroll(double steps) {
  if (!isfinite(steps) || !gallery.visible)
    return;
  gallery.scroll = fmax(-gallery.count, fmin(gallery.count, gallery.scroll + steps));
  int cells = (int)gallery.scroll;
  int64_t first = (int64_t)gallery.first + cells, max = gallery.count - gallery.visible;
  gallery.first = (int)(first < 0 ? 0 : first > max ? max : first);
  gallery.scroll -= cells;
}

static void box(uint32_t *frame, int x, int y, int w, int h, uint32_t color) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++)
      frame[(size_t)j * gallery.w + i] = color;
}

static void draw_thumbnail(uint32_t *frame, const img *image, int x, int y, int w, int h) {
  double scale = fmin((double)w / image->w, (double)h / image->h);
  int dw = clamp((int)lround(image->w * scale), 1, w), dh = clamp((int)lround(image->h * scale), 1, h);
  x += (w - dw) / 2;
  y += (h - dh) / 2;
  for (int j = 0; j < dh; j++) {
    for (int i = 0; i < dw; i++) {
      const uint8_t *p = image->p + ((size_t)(j * image->h / dh) * image->w + i * image->w / dw) * 4;
      unsigned bg = (((i / 6) ^ (j / 6)) & 1 ? 0x99 : 0x66) * (255 - p[3]);
      uint32_t pixel = 0;
      for (int c = 0; c < 3; c++)
        pixel = (pixel << 8) | (p[c] * p[3] + bg + 127) / 255;
      frame[(size_t)(y + j) * gallery.w + x + i] = pixel;
    }
  }
}

static void arrow(uint32_t *frame, int center, int direction, int enabled) {
  int s = (int)lround(gallery.scale), y = gallery.top + gallery.height / 2;
  uint32_t color = enabled ? view_theme()->text : view_theme()->muted;
  for (int i = 0; i < 5; i++) {
    int x = center + direction * (2 - i) * s;
    box(frame, x, y - i * s, s, s, color);
    box(frame, x, y + i * s, s, s, color);
  }
}

void gallery_draw(uint32_t *frame, int w, int h, char **paths, int current, const img *source) {
  if (!gallery.height)
    return;
  const ViewTheme *theme = view_theme();
  gallery.retry = 0;
  collect_preview();
  box(frame, 0, gallery.top, w, gallery.height, theme->panel);
  box(frame, 0, gallery.top, w, 1, theme->border);
  int x = gallery.left + gallery.button, y = gallery.top, pad = (int)lround(4 * gallery.scale);
  int edge = gallery.visible * gallery.cell;
  arrow(frame, gallery.left + gallery.button / 2, -1, gallery.first > 0);
  arrow(frame, x + edge + gallery.button / 2, 1, gallery.first + gallery.visible < gallery.count);
  int first_missing = -1;
  int label_h = (int)lround(18 * gallery.scale);
  int thumb_w = gallery.cell - 4 * pad, thumb_h = gallery.height - 5 * pad - label_h;
  struct paint_font font;
  paint_font_open(&font, frame, w, gallery.top, gallery.height, gallery.scale);
  for (int i = 0; i < gallery.visible; i++, x += gallery.cell) {
    int index = gallery.first + i;
    struct preview *p = cached(index);
    if ((!p || !p->image.p) && index == current && source) {
      img image = thumbnail(source);
      if (image.p) {
        cache(index, image);
        p = cached(index);
      }
    }
    if (!p && first_missing < 0)
      first_missing = index;
    if (p)
      p->used = ++gallery.clock;
    int selected = index == current;
    box(frame, x + pad / 2, y + pad, gallery.cell - pad, gallery.height - 2 * pad,
        selected ? theme->accent : theme->border);
    box(frame, x + pad, y + 2 * pad, gallery.cell - 2 * pad, gallery.height - 4 * pad,
        selected ? theme->selection : theme->control);
    if (p && p->image.p)
      draw_thumbnail(frame, &p->image, x + 2 * pad, y + 2 * pad, thumb_w, thumb_h);
    else
      paint_font_draw(&font, x + 2 * pad, y + 2 * pad, thumb_w, thumb_h, p ? "?" : ".", PAINT_FONT_CAPTION,
                      selected ? theme->selection_text : theme->muted);
    paint_font_draw(&font, x + 2 * pad, h - 2 * pad - label_h, thumb_w, label_h, im_basename(paths[index]),
                    PAINT_FONT_CAPTION, selected ? theme->selection_text : theme->text);
  }
  paint_font_close(&font);
  if (!decode && first_missing >= 0) {
    if (!strcmp(paths[first_missing], "-") || !start_preview(paths[first_missing], first_missing)) {
      cache(first_missing, (img){0});
      // Queue another frame so the next visible file can get a preview.
      gallery.retry = 1;
    }
  }
}

int gallery_pending(void) { return gallery.height && (decode || gallery.retry); }

int gallery_changed(void) { return gallery.height && (view_task_ready(decode) || gallery.retry); }

void gallery_close(void) {
  view_task_discard(&decode);
  for (int i = 0; i < CACHE_COUNT; i++)
    free(gallery.cache[i].image.p);
  for (int i = 0; i < ORIGINAL_COUNT; i++)
    free(gallery.originals[i].original.image.p);
  memset(&gallery, 0, sizeof gallery);
  gallery.reveal = -1;
}
