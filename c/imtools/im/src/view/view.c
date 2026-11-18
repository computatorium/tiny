#include "../../../common/settings_write.h"
#include "../../../common/publish.h"
#include "im.h"
#include "edit.h"
#include "gallery.h"
#include "paintbar.h"
#include "brush_preview.h"
#include "paint_font.h"
#include "feedback.h"
#include "paint_palette.h"
#include "color_job.h"
#include "capture.h"
#include "job.h"
#include "nav_decode.h"
#include "theme.h"
#include "view.h"
#include "../../../common/terminal.h"
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
#include "im_icon.h"
#endif
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#endif

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
uint8_t *view_icon_rgba(void) {
  img icon;
  if (ico_dec(imtools_icon, sizeof imtools_icon, &icon))
    return NULL;
  if (icon.w == VIEW_ICON_EDGE && icon.h == VIEW_ICON_EDGE)
    return icon.p;
  free(icon.p);
  return NULL;
}
#endif

static int export_format = PNG, export_quality = -1;
static char **paths;
static int npaths, cur = -1, stdin_index, fit = 1, W = 1, H = 1, handoff;
static int window_h = 1, thumbnails, gallery_press = GALLERY_NONE;
static double ui_scale = 1;
static int navigation_index = -1, navigation_step;
static ViewPaths *browse_paths;
static ViewTask *browse_slots[2], *stdin_task;
static int browse_slot = -1, browse_index = -1, browse_step, browse_stdin, stdin_failed;
static uint64_t browse_revision;
typedef struct {
  int index, fraction;
} sample;

typedef struct {
  int x0, y0, x1, y1;
} rect;

enum { EDIT_TILE_EDGE = IM_DITHER_TILE_EDGE };
typedef struct edit_tile {
  struct edit_tile *next;
  union {
    uint8_t *coverage;
    uint8_t *mapped;
  };
  int x, y, w, h;
  unsigned scratch_bytes;
  int blur_samples;
  int row_spans;
  uint8_t rgba[];
} edit_tile;

typedef struct {
  int w, h, x, y, crop_w, crop_h;
  uint8_t rgba[];
} crop_border;

typedef struct {
  img image;
  edit_tile *tiles;
  crop_border *border;
  rect area;
  size_t bytes;
  uint64_t revision;
  int command;
} edit_action;

static img pic, stdin_pic, levels[sizeof(int) * CHAR_BIT];
static int nlevels;
static rect mip_dirty;
static sample *columns;
static size_t columns_capacity;
static int tool, selecting, dragging, painting, helping;
static im_brush_kind brush_kind = IM_BRUSH_VELOCITY;
static im_brush brush;
static ColorMenuOptions dither_options;
static uint32_t stroke_seed = 0x85ebca6bu;
static int palette_index, shelf_enabled, shelf_pressed = PAINTBAR_NONE, shelf_capture;
static double hover_x = -1, hover_y = -1, shelf_x = -1, shelf_y = -1;
static int shelf_detached, shelf_drop, shelf_scroll_item = PAINTBAR_NONE;
static double shelf_scroll_steps;
enum color_target { COLOR_IDLE, COLOR_BRUSH, COLOR_ADD, COLOR_EDIT };
static struct {
  enum color_target target;
  int palette, swatch, sampling;
  uint32_t initial;
  uint64_t revision;
} picker;
static int context_swatch = -1, context_palette = -1, previous_swatch = -1;
static uint64_t context_revision;
static double swatch_click, swatch_click_x, swatch_click_y;
static int swatch_drag = -1, swatch_edge;
static double press_x, press_y, next_page;
static double event_time(void);
static uint64_t revision, preserved_revision, next_revision;
static uint32_t brush_color = IMTOOLS_BRUSH_COLOR, redact_color = IMTOOLS_REDACT_COLOR;
static int default_brush_size = IMTOOLS_BRUSH_SIZE, brush_sizes[IM_BRUSH_COUNT];
static int blur_radius = IMTOOLS_BLUR_RADIUS;
static im_blur_method blur_method = IM_BLUR_BOX;
static edit_action history[IMTOOLS_EDIT_HISTORY], stroke;
static int history_len, history_cursor;
static size_t history_bytes;
static edit_tile **tile_index;
static size_t tile_capacity, tile_count;
static double brush_x, brush_y;
enum { PEN_ONSET_MS = 24 };
static const double pen_min_width = .24;
typedef struct {
  double x, y, time;
} pen_point;
static struct {
  double x, y, time, pressure, tick, filtered_x, filtered_y, speed, width;
  int provisional, trackpad, awaiting_pressure, onset_count;
  pen_point onset[8];
} pen;
_Static_assert(IMTOOLS_EDIT_HISTORY > 0, "edit history requires at least one entry");
_Static_assert(IMTOOLS_EDIT_HISTORY_BYTES > 0, "edit history requires a positive byte budget");
_Static_assert(IMTOOLS_BRUSH_SIZE >= IMTOOLS_BRUSH_SIZE_MIN && IMTOOLS_BRUSH_SIZE <= IMTOOLS_BRUSH_SIZE_MAX,
               "default brush size out of range");
_Static_assert(IMTOOLS_BLUR_RADIUS >= IMTOOLS_BLUR_RADIUS_MIN && IMTOOLS_BLUR_RADIUS <= IMTOOLS_BLUR_RADIUS_MAX,
               "default blur radius out of range");
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
static int help_scroll;
#endif
// Selection endpoints lie on pixel edges. The far edge may equal the image width or height.
static int ax, ay, bx, by;
static double zoom = 1, px, py, last_x, last_y;
static char title[1024], status[256];
static uint64_t canvas_scene = 1, canvas_content;
static int canvas_block = 1;
enum { CANVAS_JOURNAL_SIZE = 128 };
// Source coordinates are shared across retained framebuffers with different presentation ages.
static rect canvas_journal[CANVAS_JOURNAL_SIZE];
static int show_bounds = 1;

int view_feedback_checked(int key) {
  return key == K_SHOW_BOUNDS ? show_bounds : key - K_FEEDBACK_AUTO == view_feedback_current_mode();
}

static void announce_status(void) {
  if (shelf_enabled)
    view_feedback_show(status);
}
static void set_status(const char *format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(status, sizeof status, format, args);
  va_end(args);
  announce_status();
}

static ColorJob *color_job;
static ViewTask *color_task;

static int color_job_pending(void);
static int color_job_changed(void);

static void color_job_cancel(void) {
  if (color_job)
    atomic_store_explicit(&color_job->canceled, 1, memory_order_relaxed);
}

// Defer freeing a source buffer until the color job no longer needs it.
static void release_pixels(uint8_t *pixels) {
  if (color_job && color_job->source.p == pixels)
    color_job->release_source = 1;
  else
    free(pixels);
}

static void discard(img image) {
  if (image.p != stdin_pic.p)
    release_pixels(image.p);
}
static void invalidate(void) {
  canvas_scene++;
  while (nlevels)
    free(levels[--nlevels].p);
  mip_dirty = (rect){0};
}
static void expand(rect *area, rect more) {
  if (more.x0 == more.x1 || more.y0 == more.y1)
    return;
  if (area->x0 == area->x1) {
    *area = more;
    return;
  }
  area->x0 = area->x0 < more.x0 ? area->x0 : more.x0;
  area->y0 = area->y0 < more.y0 ? area->y0 : more.y0;
  area->x1 = area->x1 > more.x1 ? area->x1 : more.x1;
  area->y1 = area->y1 > more.y1 ? area->y1 : more.y1;
}
static void canvas_changed(rect area) {
  if (area.x0 >= area.x1 || area.y0 >= area.y1)
    return;
  expand(&mip_dirty, area);
  canvas_journal[canvas_content++ % CANVAS_JOURNAL_SIZE] = area;
}
static void free_action(edit_action *a) {
  discard(a->image);
  free(a->border);
  while (a->tiles) {
    edit_tile *next = a->tiles->next;
    free(a->tiles->coverage);
    free(a->tiles);
    a->tiles = next;
  }
  *a = (edit_action){0};
}
static void trim_history(int count) {
  while (history_len > count) {
    edit_action *a = &history[--history_len];
    history_bytes -= a->bytes;
    free_action(a);
  }
  if (history_cursor > count)
    history_cursor = count;
}
static void add_history(edit_action a) {
  trim_history(history_cursor);
  // Transforms can be replayed from their command if another edit needs the cached pixels.
  for (int i = 0; i < history_len && history_bytes > IMTOOLS_EDIT_HISTORY_BYTES - a.bytes; i++) {
    edit_action *old = &history[i];
    if (old->command && old->image.p) {
      discard(old->image);
      old->image = (img){0};
      history_bytes -= old->bytes;
      old->bytes = 0;
    }
  }
  int evict = 0;
  while (history_len - evict == IMTOOLS_EDIT_HISTORY || history_bytes > IMTOOLS_EDIT_HISTORY_BYTES - a.bytes) {
    history_bytes -= history[evict].bytes;
    free_action(&history[evict++]);
  }
  if (evict) {
    history_len -= evict;
    memmove(history, history + evict, (size_t)history_len * sizeof *history);
  }
  history[history_len++] = a;
  history_cursor = history_len;
  history_bytes += a.bytes;
}
typedef struct {
  uint8_t x, w;
} edit_row;

static void swap_row(uint8_t *restrict dst, uint8_t *restrict saved, size_t bytes) {
  uint8_t temporary[1024];
  if (bytes == 4) {
    uint32_t pixel;
    memcpy(&pixel, dst, sizeof pixel);
    memcpy(dst, saved, sizeof pixel);
    memcpy(saved, &pixel, sizeof pixel);
    return;
  }
  while (bytes > sizeof temporary) {
    memcpy(temporary, dst, sizeof temporary);
    memcpy(dst, saved, sizeof temporary);
    memcpy(saved, temporary, sizeof temporary);
    dst += sizeof temporary;
    saved += sizeof temporary;
    bytes -= sizeof temporary;
  }
  memcpy(temporary, dst, bytes);
  memcpy(dst, saved, bytes);
  memcpy(saved, temporary, bytes);
}

static void swap_tiles(const edit_action *a) {
  size_t stride = (size_t)pic.w * 4;
  for (edit_tile *t = a->tiles; t; t = t->next) {
    uint8_t *p = pic.p + (size_t)t->y * stride + (size_t)t->x * 4;
    uint8_t *saved = t->rgba;
    if (t->row_spans) {
      saved += (size_t)t->h * sizeof(edit_row);
      for (int j = 0; j < t->h; j++) {
        edit_row row;
        memcpy(&row, t->rgba + (size_t)j * sizeof row, sizeof row);
        size_t bytes = (size_t)row.w * 4;
        if (bytes) {
          swap_row(p + (size_t)j * stride + row.x * 4, saved, bytes);
          saved += bytes;
        }
      }
    } else {
      size_t bytes = (size_t)t->w * 4;
      if (bytes == stride)
        swap_row(p, saved, bytes * t->h);
      else
        for (int j = 0; j < t->h; j++)
          swap_row(p + (size_t)j * stride, saved + (size_t)j * bytes, bytes);
    }
  }
  canvas_changed(a->area);
}

static rect changed_bounds(const edit_tile *t, edit_row *rows, size_t *span_pixels) {
  size_t bytes = (size_t)t->w * 4, stride = (size_t)pic.w * 4;
  const uint8_t *start = pic.p + (size_t)t->y * stride + (size_t)t->x * 4;
  rect changed = {0};
  for (int j = 0; j < t->h; j++) {
    const uint8_t *p = start + (size_t)j * stride, *old = t->rgba + (size_t)j * bytes;
    if (!memcmp(p, old, bytes))
      continue;
    int left = 0, right = t->w;
    while (!memcmp(p + (size_t)left * 4, old + (size_t)left * 4, 4))
      left++;
    while (right > left + 1 && !memcmp(p + (size_t)(right - 1) * 4, old + (size_t)(right - 1) * 4, 4))
      right--;
    if (rows) {
      rows[j] = (edit_row){left, right - left};
      *span_pixels += (size_t)(right - left);
    }
    expand(&changed, (rect){left, j, right, j + 1});
    if (!rows && changed.x0 == 0 && changed.x1 == t->w) {
      for (int k = t->h - 1; k > j; k--)
        if (memcmp(start + (size_t)k * stride, t->rgba + (size_t)k * bytes, bytes)) {
          changed.y1 = k + 1;
          break;
        }
      break;
    }
  }
  return changed;
}

static size_t tile_bytes(const edit_tile *t) { return sizeof *t + (size_t)t->w * t->h * 4; }

static void compact_stroke(void) {
  stroke.area = (rect){0};
  for (edit_tile **link = &stroke.tiles; *link;) {
    edit_tile *t = *link;
    size_t original = tile_bytes(t);
    stroke.bytes -= t->scratch_bytes;
    free(t->coverage);
    t->coverage = NULL;
    t->scratch_bytes = 0;
    edit_row rows[EDIT_TILE_EDGE] = {0};
    size_t span_pixels = 0;
    rect r = changed_bounds(t, painting ? rows : NULL, &span_pixels);
    int w = r.x1 - r.x0, h = r.y1 - r.y0;
    if (!w) {
      *link = t->next;
      stroke.bytes -= original;
      free(t);
      continue;
    }

    expand(&stroke.area, (rect){t->x + r.x0, t->y + r.y0, t->x + r.x1, t->y + r.y1});
    size_t rectangle = (size_t)w * h * 4;
    size_t spans = span_pixels * 4 + (size_t)h * sizeof *rows;
    int packed = painting && spans < rectangle;
    size_t bytes = sizeof *t + (packed ? spans : rectangle);
    if (bytes < original) {
      // Pack rows toward the start, then make room for the span table.
      uint8_t *dst = t->rgba;
      for (int j = r.y0; j < r.y1; j++) {
        int left = packed ? rows[j].x : r.x0;
        size_t width = (size_t)(packed ? rows[j].w : w) * 4;
        memmove(dst, t->rgba + ((size_t)j * t->w + left) * 4, width);
        dst += width;
        if (packed)
          rows[j].x = width ? left - r.x0 : 0;
      }
      if (packed) {
        size_t table = (size_t)h * sizeof *rows;
        memmove(t->rgba + table, t->rgba, span_pixels * 4);
        memcpy(t->rgba, rows + r.y0, table);
      }
      t->x += r.x0;
      t->y += r.y0;
      t->w = w;
      t->h = h;
      t->row_spans = packed;
      edit_tile *compact = realloc(t, bytes);
      if (compact) {
        *link = compact;
        stroke.bytes -= original - bytes;
      }
    }
    link = &(*link)->next;
  }
}
static void clear_tile_index(void) {
  free(tile_index);
  tile_index = NULL;
  tile_capacity = tile_count = 0;
}
static void finish_stroke(int apply) {
  if (stroke.area.x0 != stroke.area.x1) {
    if (apply) {
      compact_stroke();
      if (stroke.tiles) {
        add_history(stroke);
        stroke = (edit_action){0};
      } else {
        revision = stroke.revision;
      }
    } else {
      swap_tiles(&stroke);
      revision = stroke.revision;
    }
  }
  free_action(&stroke);
  clear_tile_index();
  if (painting)
    dragging = 0;
  painting = 0;
}
static void reset_selection(void) {
  selecting = dragging = 0;
  ax = ay = bx = by = 0;
}
static void stop_swatch_drag(void) {
  if (swatch_drag >= 0)
    paintbar_drag(-1, -1, 0, 0);
  swatch_drag = -1;
  swatch_edge = 0;
}
static void reset_geometry(void) {
  view_color_cancel();
  stop_swatch_drag();
  fit = 1;
  px = py = 0;
  tool = VIEW_TOOL_PAN;
  shelf_capture = shelf_drop = 0;
  shelf_pressed = PAINTBAR_NONE;
  reset_selection();
  view_resize(W, window_h);
}
static void show_image(int index, img image) {
  color_job_cancel();
  finish_stroke(0);
  discard(pic);
  trim_history(0);
  invalidate();
  pic = image;
  cur = index;
  if (index == stdin_index && npaths > 1)
    stdin_pic = image;
  gallery_reveal(cur);
  revision = preserved_revision = next_revision = 0;
  navigation_index = browse_index = browse_slot = -1;
  browse_stdin = 0;
  status[0] = 0;
  view_feedback_clear();
  reset_geometry();
}
static int wrapped(int i) { return i < 0 ? npaths - 1 : i == npaths ? 0 : i; }
static int load(int i, int step) {
  if (npaths <= 0)
    return 0;
  for (int tries = 0; tries < (step ? npaths : 1); tries++, i += step) {
    i = wrapped(i);
    if (i == cur)
      break;
    img im = i == stdin_index ? stdin_pic : (img){0};
    if (!im.p && im_load_file(paths[i], &im, NULL, NULL) < 0) {
      if (i == stdin_index)
        stdin_failed = 1;
      continue;
    }
    show_image(i, im);
    return 1;
  }
  return 0;
}
static void cancel_navigation(void) {
  if (navigation_index >= 0 || browse_index >= 0) {
    view_paths_cancel(browse_paths);
    navigation_index = browse_index = browse_slot = -1;
    browse_stdin = 0;
    status[0] = 0;
  }
}
static void browse_failed(void) {
  cancel_navigation();
  set_status("Could not open image");
}
static void start_browse(void) {
  if (browse_index < 0 || browse_slot >= 0 || browse_stdin)
    return;
  if (browse_index == stdin_index && !stdin_failed) {
    if (stdin_pic.p)
      show_image(stdin_index, stdin_pic);
    else {
      if (!stdin_task)
        stdin_task = view_decode_stdin();
      if (stdin_task)
        browse_stdin = 1;
      else
        browse_failed();
    }
    return;
  }
  for (int i = 0; i < 2; i++) {
    if (browse_slots[i])
      continue;
    browse_slots[i] = view_decode_start(browse_paths, browse_index, browse_step, cur, stdin_failed,
                                        gallery_take_original(browse_index));
    if (browse_slots[i])
      browse_slot = i;
    else
      browse_failed();
    return;
  }
}
static int browse_changed(void) {
  int changed = 0, index;
  img image = {0};
  if (browse_index >= 0 && browse_revision != revision) {
    cancel_navigation();
    changed = 1;
  }
  int result = view_decode_take(&stdin_task, &image, &index);
  if (result) {
    if (result > 0)
      stdin_pic = image;
    else
      stdin_failed = 1;
    if (browse_stdin) {
      browse_stdin = 0;
      if (result > 0)
        show_image(stdin_index, stdin_pic);
      else if (!browse_step)
        browse_failed();
      // Directional navigation continues after a failed stdin decode.
      changed = 1;
    }
  }
  for (int i = 0; i < 2; i++) {
    result = view_decode_take(&browse_slots[i], &image, &index);
    if (!result)
      continue;
    if (i != browse_slot) {
      if (result > 0)
        free(image.p);
      continue;
    }
    browse_slot = -1;
    if (result < 0)
      browse_failed();
    else if (index == stdin_index)
      browse_index = stdin_index;
    else
      show_image(index, image);
    changed = 1;
  }
  start_browse();
  return changed;
}
static int open_target(int target, int step) {
  if (!shelf_enabled) {
    if (!load(target, step) && !step)
      set_status("Could not open image");
    return 1;
  }
  cancel_navigation();
  color_job_cancel();
  browse_index = target;
  browse_step = step;
  browse_revision = revision;
  snprintf(status, sizeof status, "Opening image...  Esc to cancel");
  start_browse();
  return 1;
}
static int navigation_position(void) {
  return navigation_index >= 0 ? navigation_index : browse_index >= 0 ? browse_index : cur;
}
static int navigate(int index, int step) {
  int target = wrapped(index);
  if (npaths < 2)
    return 0;
  if (target == cur) {
    cancel_navigation();
    return 1;
  }
  if (revision && revision != preserved_revision) {
    cancel_navigation();
    navigation_index = target;
    navigation_step = step;
    snprintf(status, sizeof status, "Unsaved edits. Enter to discard or Esc to cancel.");
    return 1;
  }
  return open_target(target, step);
}
static double fit_scale(void) {
  if (!pic.p)
    return 1;
  return fmin(1, fmin((double)W / pic.w, (double)H / pic.h));
}
static double scale(void) { return fit ? fit_scale() : zoom; }
static void constrain(void) {
  double s = scale(), dw = pic.w * s, dh = pic.h * s;
  // Keep at least 32 device pixels of the image visible, or the full extent if it is smaller.
  double lx = fmax(0, (W + dw) / 2 - fmin(32, fmin(W, dw)));
  double ly = fmax(0, (H + dh) / 2 - fmin(32, fmin(H, dh)));
  px = fmin(lx, fmax(-lx, px));
  py = fmin(ly, fmax(-ly, py));
}
static void origin(double *x, double *y) {
  double s = scale();
  *x = (W - pic.w * s) / 2 + px;
  *y = (H - pic.h * s) / 2 + py;
}
size_t view_framebuffer_bytes(int w, int h) {
  if (w <= 0 || h <= 0 || w > INT_MAX / 4 || (uint64_t)w * h > INT_MAX / 4)
    return 0;
  return (size_t)w * h * 4;
}
int view_framebuffer(uint32_t **fb, size_t *capacity, int w, int h) {
  size_t bytes = view_framebuffer_bytes(w, h);
  if (!bytes)
    return -1;
  if (bytes > *capacity) {
    void *p = realloc(*fb, bytes);
    if (!p)
      return -1;
    *fb = p;
    *capacity = bytes;
  }
  return 0;
}
void view_ui_scale(double scale) {
  if (isfinite(scale))
    ui_scale = fmax(1, fmin(4, scale));
}
void view_resize(int w, int h) {
  if (!view_framebuffer_bytes(w, h))
    return;
  W = w;
  window_h = h;
  int bottom = h - gallery_layout(w, h, ui_scale, thumbnails ? npaths : 0);
  int swatches = view_paint_visible() ? view_palette_at(palette_index)->count : -1;
  int bar = shelf_detached ? 0 : paintbar_layout(w, bottom, ui_scale, swatches);
  if (!shelf_detached && swatches >= 0 && !bar && bottom < h && (bar = paintbar_layout(w, h, ui_scale, swatches))) {
    gallery_layout(w, h, ui_scale, 0);
    bottom = h;
  }
  if (!shelf_detached && !bar && shelf_capture)
    shelf_pressed = PAINTBAR_NONE;
  H = bottom - bar;
  constrain();
}
int view_can_browse(void) { return npaths > 1; }
int view_thumbnails(void) { return thumbnails; }
int view_controls_over(double x, double y) {
  return !helping && (gallery_over(x, y) || (!shelf_detached && paintbar_over(x, y)));
}
int view_controls_scroll(double x, double y, double steps) {
  if (!view_controls_over(x, y))
    return 0;
  if (!dragging) {
    if (gallery_over(x, y))
      gallery_scroll(steps);
    else
      view_paint_scroll(x, y, steps);
  }
  return 1;
}
int view_work_pending(void) {
  return swatch_edge || browse_slots[0] || browse_slots[1] || stdin_task || view_feedback_pending() ||
         color_job_pending() || view_capture_pending() || (!helping && gallery_pending());
}
int view_work_changed(void) {
  int changed = browse_changed();
  if (swatch_edge && event_time() >= next_page) {
    paintbar_page(swatch_edge);
    paintbar_drag(swatch_drag, paintbar_drop_target(shelf_x, shelf_y), shelf_x, shelf_y);
    next_page = event_time() + 250;
    changed = 1;
  }
  if (view_capture_changed(status, sizeof status)) {
    announce_status();
    changed = 1;
  }
  changed |= color_job_changed();
  changed |= !helping && gallery_changed();
  return (changed != 0) | (view_feedback_tick() ? VIEW_WORK_NOTICE : 0);
}
void view_image_size(int *w, int *h) {
  *w = pic.w;
  *h = pic.h;
}
const uint8_t *view_image_rgba(int *w, int *h) {
  view_image_size(w, h);
  return pic.p;
}
int view_tool(void) { return tool; }
int view_brush_type(void) { return brush_kind; }
int view_palette_key_enabled(int key) {
  return view_palette_edit_enabled((ViewPaletteEdit)(key - K_PALETTE_CREATE), palette_index, brush_color);
}
int view_can_undo(void) { return history_cursor > 0 || (painting && stroke.area.x0 != stroke.area.x1); }
int view_can_redo(void) { return history_cursor < history_len && stroke.area.x0 == stroke.area.x1; }
uint32_t view_brush_color(void) { return brush_color; }
int view_brush_size(void) { return brush_sizes[brush_kind] ? brush_sizes[brush_kind] : default_brush_size; }
int view_blur_radius(void) { return blur_radius; }
int view_blur_method(void) { return blur_method; }
uint32_t view_redact_color(void) { return redact_color; }
uint32_t view_color_initial(void) { return picker.target == COLOR_IDLE ? brush_color : picker.initial; }
const char *view_color_title(void) {
  return picker.target == COLOR_EDIT ? "Edit Swatch" : picker.target == COLOR_ADD ? "Add Swatch" : "Brush Color";
}
int view_color_sampling(void) { return picker.sampling; }
void view_color_cancel(void) {
  picker.target = COLOR_IDLE;
  picker.sampling = 0;
}
static int swatch_context_valid(void) {
  const ViewPalette *palette = view_palette_at(palette_index);
  return palette && context_palette == palette_index && context_revision == view_palette_revision() &&
         context_swatch >= 0 && context_swatch < palette->count;
}
static int choose_color(enum color_target target, int sampling) {
  if (target == COLOR_EDIT && !swatch_context_valid())
    return 0;
  picker.target = target;
  picker.palette = palette_index;
  picker.swatch = target == COLOR_EDIT ? context_swatch : -1;
  picker.revision = view_palette_revision();
  picker.initial = target == COLOR_EDIT ? view_palette_at(palette_index)->colors[context_swatch] : brush_color;
  picker.sampling = sampling;
  previous_swatch = -1;
  if (sampling)
    set_status("Click an image pixel • Esc to cancel");
  return sampling ? 1 : VIEW_BRUSH_COLOR;
}
void view_set_brush_color(uint32_t rgba) {
  finish_stroke(1);
  if (brush_color != rgba) {
    brush_color = rgba;
    set_status("Brush color #%08X", (unsigned)rgba);
  }
}
void view_color_accept(uint32_t rgba) {
  if (picker.target == COLOR_IDLE)
    return;
  if (picker.target == COLOR_BRUSH) {
    view_set_brush_color(rgba);
    return;
  }
  int index = picker.swatch;
  const ViewPalette *palette = view_palette_at(palette_index);
  int valid = palette && picker.palette == palette_index && picker.revision == view_palette_revision() &&
              (index < 0 || (index < palette->count && palette->colors[index] == picker.initial));
  view_color_cancel();
  if (!valid) {
    set_status("Palette changed. Choose the swatch again.");
    return;
  }
  if (index >= 0 && rgba == palette->colors[index]) {
    view_set_brush_color(rgba);
    set_status("Swatch unchanged");
    return;
  }
  int changed = index < 0 ? view_palette_insert(&palette_index, -1, rgba, status, sizeof status)
                          : view_palette_replace(&palette_index, index, rgba, status, sizeof status);
  if (changed) {
    brush_color = rgba;
    paintbar_reveal(index < 0 ? view_palette_at(palette_index)->count - 1 : index);
    set_status("%s swatch #%08X", index < 0 ? "Added" : "Updated", (unsigned)rgba);
  } else
    announce_status();
  view_resize(W, window_h);
}
void view_set_brush_size(int size) {
  if (size < IMTOOLS_BRUSH_SIZE_MIN || size > IMTOOLS_BRUSH_SIZE_MAX)
    return;
  finish_stroke(1);
  brush_sizes[brush_kind] = size;
}
static const char *const appearance_names[] = {"system", "light", "dark"};

void view_config_setting(const char *key, const char *value) {
  view_palette_config(key, value);
  color_menu_config(key, value);
  if (!strcmp(key, "im.quality"))
    export_quality = imtools_config_int(value, 0, 100, export_quality);
  else if (!strcmp(key, "im.feedback"))
    view_feedback_mode(value);
  else if (!strcmp(key, "im.bounds")) {
    if (!strcmp(value, "on") || !strcmp(value, "off"))
      show_bounds = !strcmp(value, "on");
  } else if (!strcmp(key, "im.brush_color"))
    im_edit_color(value, &brush_color);
  else if (!strcmp(key, "im.brush_type")) {
    int kind = im_brush_parse(value);
    if (kind >= 0)
      brush_kind = (im_brush_kind)kind;
  } else if (!strcmp(key, "im.brush_size"))
    default_brush_size = imtools_config_int(value, IMTOOLS_BRUSH_SIZE_MIN, IMTOOLS_BRUSH_SIZE_MAX, default_brush_size);
  else if (!strcmp(key, "im.blur_radius"))
    blur_radius = imtools_config_int(value, IMTOOLS_BLUR_RADIUS_MIN, IMTOOLS_BLUR_RADIUS_MAX, blur_radius);
  else if (!strcmp(key, "im.blur_method")) {
    int method = im_blur_parse(value);
    if (method >= 0)
      blur_method = (im_blur_method)method;
  } else if (!strcmp(key, "im.redact_color"))
    im_edit_color(value, &redact_color);
  else if (!strcmp(key, "im.appearance")) {
    for (int i = VIEW_APPEARANCE_SYSTEM; i <= VIEW_APPEARANCE_DARK; i++)
      if (!strcmp(value, appearance_names[i]))
        view_theme_set_mode((ViewAppearance)i);
  }
}
void view_ready(void) {
  if (handoff) {
    fputc('R', stdout);
    fflush(stdout);
    fclose(stdout);
    handoff = 0;
  }
}
static const char *area_tool(void) {
  switch (tool) {
  case VIEW_TOOL_CROP:
    return "Crop";
  case VIEW_TOOL_BLUR:
    return "Blur";
  case VIEW_TOOL_REDACT:
    return "Redact";
  }
  return NULL;
}
int view_selection(int *x, int *y, int *w, int *h) {
  *x = ax < bx ? ax : bx;
  *y = ay < by ? ay : by;
  *w = abs(bx - ax);
  *h = abs(by - ay);
  return area_tool() && *w > 0 && *h > 0;
}
const char *view_status(void) { return status; }
const char *view_title(void) {
  const char *base = im_basename(cur >= 0 ? paths[cur] : "im");
  int x, y, w, h;
  view_selection(&x, &y, &w, &h);
  char selection[100] = "";
  const char *area = area_tool();
  char blur_label[32];
  if (tool == VIEW_TOOL_BLUR) {
    snprintf(blur_label, sizeof blur_label, "Blur %s %dpx", im_blur_name(blur_method), blur_radius);
    area = blur_label;
  }
  if (area) {
    if (w && h)
      snprintf(selection, sizeof selection, " | %s %dx%d @ %d,%d (Enter apply, Esc cancel)", area, w, h, x, y);
    else
      snprintf(selection, sizeof selection, " | %s (drag to select, Esc cancel)", area);
  } else if (tool == VIEW_TOOL_BRUSH && brush_kind == IM_BRUSH_DITHER)
    snprintf(selection, sizeof selection, " | Dither %dpx, %s %d%%", view_brush_size(),
             im_dither_names[color_menu_method()], color_menu_strength());
  else if (tool == VIEW_TOOL_BRUSH && brush_kind == IM_BRUSH_BLUR)
    snprintf(selection, sizeof selection, " | Blur %dpx, %s radius %dpx", view_brush_size(), im_blur_name(blur_method),
             blur_radius);
  else if (tool == VIEW_TOOL_BRUSH)
    snprintf(selection, sizeof selection, " | %s %dpx #%08x", im_brush_name(brush_kind), view_brush_size(),
             (unsigned)brush_color);
  const char *hint =
      !picker.sampling && view_paint_visible() && !shelf_capture ? paintbar_hint(shelf_x, shelf_y) : NULL;
  double percent = scale() * 100;
  int precision = percent < 0.01 ? 5 : percent < 1 ? 3 : percent < 10 ? 2 : percent < 100 ? 1 : 0;
  snprintf(title, sizeof title, "%s%s  %dx%d  %.*f%%  [%d/%d]%s | %s", base, revision ? " *" : "", pic.w, pic.h,
           precision, percent, cur + 1, npaths, selection,
           hint        ? hint
           : status[0] ? status
                       : "? help");
  return title;
}
const char *view_help(void) {
  return
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
      "Esc or ? closes this help. Up and Down scroll.\n"
      "Right-click, Menu or Shift+F10 opens the menu. Use arrows and Enter to navigate.\n"
#else
      "Right-click to open the menu.\n"
#endif
      "\n"
      "N, Right, Down or Space opens the next image. P, Left or Up goes back.\n"
      "Home and End jump to the first and last image. T toggles thumbnails.\n"
      "M selects Pan. Alt-drag pans while editing. The wheel zooms at the pointer.\n"
#ifdef __APPLE__
      "On a trackpad, scroll to pan. Pinch or Control-scroll to zoom.\n"
#else
      "On supported touchpads, scroll to pan and pinch to zoom.\n"
#endif
      "+ and - zoom at the center. 0 fits, 1 shows actual pixels, and B toggles fullscreen.\n\n"
      "C selects Crop, A selects Blur Area, and X selects Redact Area. Drag a box and press Enter.\n"
      "Settings > Blur chooses the method and radius for Blur Area and the Blur brush.\n"
      "[ and ] change the blur radius in Blur Area, or the brush diameter while painting.\n"
      "R / L rotate. H / V flip. U undoes and Y redoes.\n\n"
      "D selects Brush and shows its controls. Click the brush preview or press Tab to choose a tip.\n"
      "Comma and period cycle tips. Each tip remembers its size for this session. G opens the color picker.\n"
      "Click + to choose a color or pick an image pixel. Esc cancels the pick.\n"
      "Double-click a swatch to edit it. Right-click to pick from the image or delete. Drag to reorder.\n"
      "Editing a built-in palette creates a custom copy. Colors > Paint Palette also manages Favorites.\n"
      "Hover over the left edge for the grip. Click it to float or dock. Drag back to the bottom to dock.\n"
      "The Dither brush maps colors under a stroke. Settings > Color Mapping controls its palette and method.\n"
      "Colors > Quantize Image or Dither Image maps the whole image. Esc cancels processing.\n\n"
      "Edit > Copy Image copies the edited pixels. Use Ctrl+C (Command+C on macOS).\n"
      "File > Export Format saves a copy. S exports PNG. Q quits.\n"
      "When browsing with unsaved edits, Enter discards them and Esc stays on the image.\n"
      "Esc returns to Pan from an edit tool.";
}
static size_t tile_slot(edit_tile **index, size_t capacity, int x, int y) {
  uint64_t key = (uint64_t)(unsigned)(x / EDIT_TILE_EDGE) << 32 | (unsigned)(y / EDIT_TILE_EDGE);
  key ^= key >> 30;
  key *= UINT64_C(0xbf58476d1ce4e5b9);
  key ^= key >> 27;
  size_t slot = (size_t)(key ^ (key >> 32)) & (capacity - 1);
  while (index[slot] && (index[slot]->x != x || index[slot]->y != y))
    slot = (slot + 1) & (capacity - 1);
  return slot;
}

static edit_tile *capture_rectangle(int x, int y, int w, int h, unsigned scratch_bytes) {
  size_t width = (size_t)w * 4, bytes = sizeof(edit_tile) + width * h;
  size_t available = IMTOOLS_EDIT_HISTORY_BYTES - stroke.bytes;
  if (bytes > available || scratch_bytes > available - bytes) {
    errno = EFBIG;
    return NULL;
  }
  edit_tile *t = malloc(bytes);
  if (!t) {
    errno = ENOMEM;
    return NULL;
  }
  *t = (edit_tile){.next = stroke.tiles, .x = x, .y = y, .w = w, .h = h, .scratch_bytes = scratch_bytes};
  if (scratch_bytes && !(t->coverage = calloc(scratch_bytes, 1))) {
    free(t);
    errno = ENOMEM;
    return NULL;
  }
  size_t stride = (size_t)pic.w * 4;
  const uint8_t *src = pic.p + (size_t)y * stride + (size_t)x * 4;
  if (width == stride)
    memcpy(t->rgba, src, width * h);
  else
    for (int j = 0; j < h; j++)
      memcpy(t->rgba + (size_t)j * width, src + (size_t)j * stride, width);
  stroke.tiles = t;
  stroke.bytes += bytes + scratch_bytes;
  return t;
}

static edit_tile *capture_tile(int x, int y) {
  if (stroke.tiles && stroke.tiles->x == x && stroke.tiles->y == y)
    return stroke.tiles;
  int w = pic.w - x < EDIT_TILE_EDGE ? pic.w - x : EDIT_TILE_EDGE;
  int h = pic.h - y < EDIT_TILE_EDGE ? pic.h - y : EDIT_TILE_EDGE;
  int masked = brush_kind == IM_BRUSH_VELOCITY || brush_kind == IM_BRUSH_BLUR || brush_kind == IM_BRUSH_RIBBON ||
               brush_kind == IM_BRUSH_CHARCOAL;
  unsigned mask_bytes = masked ? (unsigned)w * h : 0;
  if (brush_kind == IM_BRUSH_BLUR && blur_radius <= IM_BLUR_TILE_RADIUS_MAX)
    mask_bytes *= 5;
  if (!tile_count) {
    edit_tile *t = capture_rectangle(x, y, w, h, mask_bytes);
    if (t)
      tile_count = 1;
    return t;
  }
  if (tile_capacity) {
    edit_tile *t = tile_index[tile_slot(tile_index, tile_capacity, x, y)];
    if (t)
      return t;
  }
  if (tile_count >= tile_capacity / 2) {
    size_t capacity = tile_capacity ? tile_capacity * 2 : 16;
    if (capacity < tile_capacity || capacity > SIZE_MAX / sizeof *tile_index) {
      errno = ENOMEM;
      return NULL;
    }
    edit_tile **index = calloc(capacity, sizeof *index);
    if (!index) {
      errno = ENOMEM;
      return NULL;
    }
    for (edit_tile *t = stroke.tiles; t; t = t->next)
      index[tile_slot(index, capacity, t->x, t->y)] = t;
    free(tile_index);
    tile_index = index;
    tile_capacity = capacity;
  }
  edit_tile *t = capture_rectangle(x, y, w, h, mask_bytes);
  if (!t)
    return NULL;
  tile_index[tile_slot(tile_index, tile_capacity, x, y)] = t;
  tile_count++;
  return t;
}

static int make_writable(void) {
  int pinned = color_job && pic.p == color_job->source.p;
  if (pinned && view_task_ready(color_task)) {
    color_job_cancel();
    pinned = 0;
  }
  if (pic.p != stdin_pic.p && !pinned)
    return 0;
  img next;
  if (img_alloc(&next, pic.w, pic.h)) {
    errno = ENOMEM;
    return -1;
  }
  memcpy(next.p, pic.p, (size_t)pic.w * pic.h * 4);
  if (pinned)
    color_job_cancel();
  discard(pic);
  pic = next;
  return 0;
}

static int report_history_limit(void) {
  set_status("Edit canceled: exceeds the undo history limit");
  return 1;
}

static int edit_failed(void) {
  int error = errno;
  finish_stroke(0);
  dragging = 0;
  if (error == EFBIG)
    return report_history_limit();
  set_status("Edit failed: not enough memory");
  return 1;
}

static int edit_area(int x, int y, int w, int h) {
  if ((uint64_t)w * h * 4 + sizeof(edit_tile) > IMTOOLS_EDIT_HISTORY_BYTES)
    return report_history_limit();
  if (make_writable())
    return edit_failed();
  stroke.revision = revision;
  if (!capture_rectangle(x, y, w, h, 0))
    return edit_failed();
  int changed = tool == VIEW_TOOL_BLUR ? im_edit_blur_method(&pic, x, y, w, h, blur_radius, blur_method)
                                       : im_edit_redact(&pic, x, y, w, h, redact_color);
  if (changed < 0) {
    errno = ENOMEM;
    return edit_failed();
  }
  if (changed) {
    stroke.area = (rect){x, y, x + w, y + h};
    canvas_changed(stroke.area);
    revision = ++next_revision;
  }
  finish_stroke(1);
  reset_selection();
  status[0] = 0;
  return 1;
}

typedef struct {
  rect clip, changed;
} brush_region;

static int dither_tile(edit_tile *tile) {
  if (tile->mapped)
    return 0;
  size_t bytes = (size_t)tile->w * tile->h * 4;
  if (bytes > IMTOOLS_EDIT_HISTORY_BYTES - stroke.bytes) {
    errno = EFBIG;
    return -1;
  }
  img result = {tile->w, tile->h, malloc(bytes)};
  if (!result.p)
    return -1;
  memcpy(result.p, tile->rgba, bytes);
  if (!im_palette_apply_at(&result, &dither_options.palette, dither_options.method, dither_options.strength, tile->x,
                           tile->y)) {
    free(result.p);
    errno = ENOMEM;
    return -1;
  }
  tile->mapped = result.p;
  tile->scratch_bytes = (unsigned)bytes;
  stroke.bytes += bytes;
  return 0;
}

typedef struct {
  const uint8_t *pixels;
  int x, y, w, h, stride;
} blur_source;

static const uint8_t *stroke_pixel(void *ctx, int x, int y) {
  blur_source *src = ctx;
  if ((unsigned)(x - src->x) >= (unsigned)src->w || (unsigned)(y - src->y) >= (unsigned)src->h) {
    int tx = x / EDIT_TILE_EDGE * EDIT_TILE_EDGE, ty = y / EDIT_TILE_EDGE * EDIT_TILE_EDGE;
    edit_tile *t = stroke.tiles;
    if (t && (t->x != tx || t->y != ty))
      t = tile_capacity ? tile_index[tile_slot(tile_index, tile_capacity, tx, ty)] : NULL;
    // Every written tile has a pre-stroke snapshot. Untouched neighbors still hold their original pixels.
    *src = (blur_source){.pixels = t ? t->rgba : pic.p + ((size_t)ty * pic.w + tx) * 4,
                         .x = tx,
                         .y = ty,
                         .w = EDIT_TILE_EDGE,
                         .h = EDIT_TILE_EDGE,
                         .stride = t ? t->w : pic.w};
  }
  return src->pixels + ((size_t)(y - src->y) * src->stride + x - src->x) * 4;
}

static int blur_span(edit_tile *t, int y, int x, int end, const uint8_t *coverage, uint8_t opacity) {
  blur_source src = {0};
  uint8_t *tile = NULL;
  // A small Surface dab can touch four tile corners. Filter those pixels directly
  // until enough of a tile is in use to amortize its two full filter passes.
  if (blur_radius <= IM_BLUR_TILE_RADIUS_MAX &&
      (blur_method != IM_BLUR_SURFACE || t->blur_samples < 0 || t->blur_samples >= 192)) {
    tile = t->coverage + (size_t)t->w * t->h;
    if (t->blur_samples >= 0) {
      if (im_blur_tile(tile, pic.w, pic.h, t->x, t->y, blur_radius, blur_method, stroke_pixel, &src)) {
        errno = ENOMEM;
        return -1;
      }
      t->blur_samples = -1;
    }
  }
  size_t offset = (size_t)(y - t->y) * t->w + x - t->x;
  const uint8_t *base = t->rgba + offset * 4;
  uint8_t *dst = pic.p + ((size_t)y * pic.w + x) * 4;
  int changed = 0;
  for (int i = x; i < end; i++, offset++, base += 4, dst += 4) {
    uint8_t amount = coverage ? (coverage[i - x] * opacity + 127) / 255 : opacity;
    if (amount <= t->coverage[offset])
      continue;
    t->coverage[offset] = amount;
    uint8_t filtered[4];
    if (!tile) {
      im_blur_pixel(filtered, pic.w, pic.h, i, y, blur_radius, blur_method, stroke_pixel, &src);
      if (blur_radius <= IM_BLUR_TILE_RADIUS_MAX)
        t->blur_samples++;
    }
    changed |= im_blur_mix(dst, base, tile ? tile + offset * 4 : filtered, amount);
  }
  return changed;
}

static int paint_span(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                      im_brush_mode mode) {
  brush_region *region = ctx;
  if (y < region->clip.y0 || y >= region->clip.y1)
    return 0;
  int altered = 0;
  if (right > region->clip.x1)
    right = region->clip.x1;
  for (int x = left > region->clip.x0 ? left : region->clip.x0; x < right;) {
    int tx = x / EDIT_TILE_EDGE * EDIT_TILE_EDGE, ty = y / EDIT_TILE_EDGE * EDIT_TILE_EDGE;
    edit_tile *t = capture_tile(tx, ty);
    if (!t)
      return -1;
    int end = right < tx + t->w ? right : tx + t->w;
    uint8_t *dst = pic.p + ((size_t)y * pic.w + x) * 4;
    const uint8_t *base = t->rgba + ((size_t)(y - ty) * t->w + x - tx) * 4;
    if (brush_kind == IM_BRUSH_BLUR) {
      int result = blur_span(t, y, x, end, coverage ? coverage + (x - left) : NULL, (uint8_t)rgba);
      if (result < 0)
        return -1;
      if (result) {
        expand(&region->changed, (rect){x, y, end, y + 1});
        altered = 1;
      }
      x = end;
      continue;
    }
    if (brush_kind == IM_BRUSH_DITHER) {
      if (dither_tile(t))
        return -1;
      const uint8_t *mapped = t->mapped + (base - t->rgba);
      if (im_dither_span(dst, base, mapped, end - x, (uint8_t)rgba)) {
        expand(&region->changed, (rect){x, y, end, y + 1});
        altered = 1;
      }
      x = end;
      continue;
    }
    int first = end, last = x;
    uint8_t *mask = t->coverage ? t->coverage + ((size_t)(y - ty) * t->w + x - tx) : NULL;
    for (int i = x; i < end; i++, dst += 4, base += 4) {
      uint8_t amount = coverage ? coverage[i - left] : 255;
      if (mask) {
        if (mask[i - x] >= amount)
          continue;
        mask[i - x] = amount;
      }
      if (im_brush_pixel(dst, base, rgba, amount, mode)) {
        if (first == end)
          first = i;
        last = i + 1;
      }
    }
    if (first != end) {
      expand(&region->changed, (rect){first, y, last, y + 1});
      altered = 1;
    }
    x = end;
  }
  return altered;
}

static void paint_to(double x, double y, double width) {
  double ox, oy, s = scale();
  origin(&ox, &oy);
  brush_region region = {.clip = {(int)fmin(pic.w, fmax(0, floor(-ox / s))), (int)fmin(pic.h, fmax(0, floor(-oy / s))),
                                  (int)fmin(pic.w, fmax(0, ceil((W - ox) / s))),
                                  (int)fmin(pic.h, fmax(0, ceil((H - oy) / s)))}};
  int result = im_brush_sample(&brush, &pic, x, y, width, paint_span, &region);
  expand(&stroke.area, region.changed);
  canvas_changed(region.changed);
  if (result < 0) {
    edit_failed();
    return;
  }
  if (result) {
    if (revision == stroke.revision)
      revision = ++next_revision;
    status[0] = 0;
  }
  brush_x = x;
  brush_y = y;
}

static int transform(int command, edit_action *action) {
  size_t bytes = (size_t)pic.w * pic.h * 4, available = IMTOOLS_EDIT_HISTORY_BYTES;
  for (int i = 0; action && i < history_cursor; i++)
    if (!history[i].command)
      available -= history[i].bytes;
  int cache = action && bytes <= available;
  img next;
  if (command == 'r' || command == 'l') {
    if (im_rotate90_copy(&pic, &next, command == 'r'))
      return -1;
    if (cache)
      action->image = pic;
    else
      discard(pic);
    pic = next;
  } else {
    if (cache && !img_alloc(&next, pic.w, pic.h)) {
      memcpy(next.p, pic.p, bytes);
      action->image = pic;
      pic = next;
    } else if (make_writable())
      return -1;
    im_flip(&pic, command == 'v');
  }
  if (action && action->image.p)
    action->bytes = bytes;
  color_job_cancel();
  invalidate();
  constrain();
  return 0;
}

static void transfer_strip(uint8_t **packed, uint8_t *pixels, size_t bytes, int save) {
  if (save)
    memcpy(*packed, pixels, bytes);
  else
    memcpy(pixels, *packed, bytes);
  *packed += bytes;
}

static void transfer_border(crop_border *border, const img *full, int save) {
  size_t stride = (size_t)full->w * 4;
  size_t left = (size_t)border->x * 4;
  size_t right_edge = (size_t)(border->x + border->crop_w) * 4;
  size_t bottom = (size_t)(border->y + border->crop_h);
  uint8_t *packed = border->rgba;
  transfer_strip(&packed, full->p, (size_t)border->y * stride, save);
  if (left || right_edge != stride)
    for (int y = border->y; (size_t)y < bottom; y++) {
      uint8_t *row = full->p + (size_t)y * stride;
      transfer_strip(&packed, row, left, save);
      transfer_strip(&packed, row + right_edge, stride - right_edge, save);
    }
  transfer_strip(&packed, full->p + bottom * stride, (full->h - bottom) * stride, save);
}

static int restore_crop(crop_border *border, int redo) {
  img next;
  if (redo) {
    if (im_crop_copy(&pic, &next, border->x, border->y, border->crop_w, border->crop_h))
      return -1;
  } else {
    if (img_alloc(&next, border->w, border->h))
      return -1;
    transfer_border(border, &next, 0);
    size_t row = (size_t)border->crop_w * 4;
    for (int y = 0; y < border->crop_h; y++)
      memcpy(next.p + ((size_t)(border->y + y) * next.w + border->x) * 4, pic.p + (size_t)y * row, row);
  }
  color_job_cancel();
  discard(pic);
  pic = next;
  invalidate();
  constrain();
  return 0;
}

static int edit_image(int command) {
  int x = 0, y = 0, w = 0, h = 0;
  errno = ENOMEM;
  if (command != '\r') {
    edit_action action = {.revision = revision, .command = command};
    if (transform(command, &action))
      return edit_failed();
    add_history(action);
    revision = ++next_revision;
    reset_selection();
    status[0] = 0;
    return 1;
  }
  if (!view_selection(&x, &y, &w, &h)) {
    set_status("Drag to select an area first");
    return 1;
  }
  if (tool != VIEW_TOOL_CROP)
    return edit_area(x, y, w, h);
  if (w == pic.w && h == pic.h) {
    reset_selection();
    return 1;
  }
  edit_action a = {.image = pic, .bytes = (size_t)pic.w * pic.h * 4, .revision = revision};
  if (a.bytes > IMTOOLS_EDIT_HISTORY_BYTES) {
    size_t removed = a.bytes - (size_t)w * h * 4;
    if (removed > SIZE_MAX - sizeof(crop_border) || removed + sizeof(crop_border) > IMTOOLS_EDIT_HISTORY_BYTES)
      return report_history_limit();
    a.bytes = removed + sizeof(crop_border);
    a.border = malloc(a.bytes);
    if (!a.border)
      return edit_failed();
    *a.border = (crop_border){pic.w, pic.h, x, y, w, h};
    a.image = (img){0};
  }
  img next;
  if (im_crop_copy(&pic, &next, x, y, w, h)) {
    free(a.border);
    return edit_failed();
  }
  color_job_cancel();
  if (a.border) {
    transfer_border(a.border, &pic, 1);
    discard(pic);
  }
  add_history(a);
  status[0] = 0;
  pic = next;
  revision = ++next_revision;
  invalidate();
  reset_selection();
  constrain();
  return 1;
}

static int restore_edit(int redo) {
  cancel_navigation();
  if (redo ? !view_can_redo() : !view_can_undo()) {
    set_status("Nothing to %s", redo ? "redo" : "undo");
    return 1;
  }
  edit_action *a = &history[redo ? history_cursor : history_cursor - 1];
  if (a->command && !a->image.p) {
    int command = a->command;
    if (!redo && (command == 'r' || command == 'l'))
      command = command == 'r' ? 'l' : 'r';
    errno = ENOMEM;
    if (transform(command, NULL))
      return edit_failed();
  } else if (a->border) {
    errno = ENOMEM;
    if (restore_crop(a->border, redo))
      return edit_failed();
  } else if (a->image.p) {
    color_job_cancel();
    img other = pic;
    pic = a->image;
    a->image = other;
    invalidate();
    constrain();
  } else {
    if (make_writable())
      return edit_failed();
    swap_tiles(a);
  }
  history_cursor += redo ? 1 : -1;
  uint64_t previous = revision;
  revision = a->revision;
  a->revision = previous;
  reset_selection();
  status[0] = 0;
  return 1;
}

static int select_tool(int next) {
  view_color_cancel();
  stop_swatch_drag();
  cancel_navigation();
  shelf_capture = shelf_drop = 0;
  shelf_pressed = PAINTBAR_NONE;
  shelf_x = shelf_y = -1;
  tool = tool == next ? VIEW_TOOL_PAN : next;
  reset_selection();
  view_resize(W, window_h);
  status[0] = 0;
  return 1;
}
static int select_brush(int kind) {
  brush_kind = (im_brush_kind)kind;
  if (tool != VIEW_TOOL_BRUSH)
    select_tool(VIEW_TOOL_BRUSH);
  set_status("%s brush", im_brush_name(brush_kind));
  return 1;
}

static int color_job_pending(void) { return color_task != NULL; }

static const char *color_progress(int dither) { return dither ? "Dithering image..." : "Quantizing image..."; }

static int color_job_changed(void) {
  ColorJob *job = view_task_take(&color_task);
  if (!job)
    return 0;
  color_job = NULL;
  if (!im_palette_canceled(&job->canceled) && job->source.p == pic.p && job->revision == revision) {
    if (job->outcome < 0)
      set_status("Could not apply image colors");
    else if (!job->outcome)
      set_status("Image already uses these colors");
    else {
      size_t bytes = (size_t)pic.w * pic.h * 4;
      add_history((edit_action){.image = pic, .bytes = bytes, .revision = revision});
      pic = job->result;
      job->result = (img){0};
      revision = ++next_revision;
      invalidate();
      if (!dragging)
        reset_selection();
      set_status("%s image", job->dither ? "Dithered" : "Quantized");
    }
  } else if (!strcmp(status, color_progress(job->dither)) || !strcmp(status, "Image colors are still processing"))
    set_status("Image colors canceled");
  color_job_free(job);
  return 1;
}

static int apply_colors(int dither) {
  if (!pic.p)
    return 0;
  size_t bytes = (size_t)pic.w * pic.h * 4;
  if (bytes > IMTOOLS_EDIT_HISTORY_BYTES)
    return report_history_limit();
  if (color_job && im_palette_canceled(&color_job->canceled) && view_task_ready(color_task))
    color_job_changed();
  if (color_job_pending()) {
    set_status("Image colors are still processing");
    return 1;
  }
  ColorJob *job = calloc(1, sizeof *job);
  if (job) {
    atomic_init(&job->canceled, 0);
    job->source = pic;
    job->revision = revision;
    job->dither = dither;
    if (color_menu_snapshot(&job->options, view_palette_at(palette_index), dither)) {
      color_job_free(job);
      set_status("Choose a paint palette with at least one color");
      return 1;
    }
    (void)nthreads();
    color_task = view_task_start(job, color_job_run, color_job_free);
    if (color_task) {
      color_job = job;
      set_status("%s", color_progress(dither));
      return 1;
    }
    color_job_free(job);
  }
  set_status("Could not apply image colors");
  return 1;
}

static int save_preference(const char *key, const char *value) {
  const char *error = imtools_save_preference(key, value);
  if (error)
    set_status("%s", error);
  else
    status[0] = 0;
  return 1;
}
static int change_blur_radius(int radius) {
  if (radius < IMTOOLS_BLUR_RADIUS_MIN)
    radius = IMTOOLS_BLUR_RADIUS_MIN;
  if (radius > IMTOOLS_BLUR_RADIUS_MAX)
    radius = IMTOOLS_BLUR_RADIUS_MAX;
  char value[16];
  snprintf(value, sizeof value, "%d", radius);
  blur_radius = radius;
  save_preference("im.blur_radius", value);
  if (!status[0])
    set_status("Blur radius %d px", radius);
  return 1;
}
int view_key(int k) {
  if (k >= 'A' && k <= 'Z')
    k += 'a' - 'A';
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
  if (helping) {
    if (k == 'q')
      return -1;
    if (k == '?' || k == 27)
      helping = 0;
    else if (k == K_UP || k == K_DOWN)
      help_scroll += k == K_UP ? -1 : 1;
    else
      return 0;
    return 1;
  }
#endif
  if (picker.sampling && k == 27) {
    view_color_cancel();
    set_status("Color pick canceled");
    return 1;
  }
  if (painting)
    finish_stroke(k != 27);
  if (navigation_index >= 0) {
    if (k == '\r' || k == '\n') {
      int index = navigation_index;
      cancel_navigation();
      return open_target(index, navigation_step);
    }
    if (k == 27) {
      cancel_navigation();
      return 1;
    }
  }
  if (k == 27 && browse_index >= 0) {
    cancel_navigation();
    return 1;
  }
  if (k == 27 && color_job && !im_palette_canceled(&color_job->canceled)) {
    color_job_cancel();
    set_status("Image colors canceled");
    return 1;
  }
  if (k == 's' || (k >= K_EXPORT_FORMAT_BASE && k < K_EXPORT_FORMAT_BASE + NFMT)) {
    export_format = k == 's' ? PNG : k - K_EXPORT_FORMAT_BASE;
    return VIEW_EXPORT;
  }
  if (k == K_QUANTIZE || k == K_DITHER) {
    cancel_navigation();
    return apply_colors(k == K_DITHER);
  }
  if (k >= K_BLUR_RADIUS_BASE + IMTOOLS_BLUR_RADIUS_MIN && k <= K_BLUR_RADIUS_BASE + IMTOOLS_BLUR_RADIUS_MAX)
    return change_blur_radius(k - K_BLUR_RADIUS_BASE);
  if (k >= K_BLUR_METHOD_BASE && k < K_BLUR_METHOD_BASE + IM_BLUR_COUNT) {
    blur_method = (im_blur_method)(k - K_BLUR_METHOD_BASE);
    const char *name = im_blur_name(blur_method);
    char value[16];
    snprintf(value, sizeof value, "%c%s", name[0] + ('a' - 'A'), name + 1);
    save_preference("im.blur_method", value);
    if (!status[0])
      set_status("Blur method %s", im_blur_name(blur_method));
    return 1;
  }
  if (color_menu_set(k, status, sizeof status)) {
    announce_status();
    return 1;
  }
  if (k >= K_APPEARANCE_SYSTEM && k <= K_APPEARANCE_DARK) {
    ViewAppearance mode = (ViewAppearance)(k - K_APPEARANCE_SYSTEM);
    view_theme_set_mode(mode);
    return save_preference("im.appearance", appearance_names[mode]);
  }
  if (k >= K_FEEDBACK_AUTO && k <= K_SHOW_BOUNDS) {
    static const char *const modes[] = {"auto", "static", "off"};
    const char *key = k == K_SHOW_BOUNDS ? "im.bounds" : "im.feedback";
    const char *value = k == K_SHOW_BOUNDS ? (show_bounds ? "off" : "on") : modes[k - K_FEEDBACK_AUTO];
    view_config_setting(key, value);
    return save_preference(key, value);
  }
  if (k >= K_BRUSH_TYPE_BASE && k < K_BRUSH_TYPE_BASE + IM_BRUSH_COUNT)
    return select_brush(k - K_BRUSH_TYPE_BASE);
  switch (k) {
  case K_CAPTURE_REGION:
  case K_CAPTURE_ALL:
  case K_CAPTURE_COLOR: {
    int result = view_capture_start(k, status, sizeof status);
    announce_status();
    return result;
  }
  case K_BRUSH_PICKER:
    if (tool != VIEW_TOOL_BRUSH)
      select_tool(VIEW_TOOL_BRUSH);
    return VIEW_BRUSH_PICKER;
  case '\t':
    return view_paint_visible() ? VIEW_BRUSH_PICKER : 0;
  case K_PAINT_DOCK:
    if (tool != VIEW_TOOL_BRUSH) {
      select_tool(VIEW_TOOL_BRUSH);
      if (shelf_detached)
        return 1;
    }
    return VIEW_PAINT_DOCK;
  case 'q':
    return -1;
  case 27:
    if (tool == VIEW_TOOL_PAN)
      return -1;
    return select_tool(VIEW_TOOL_PAN);
  case K_RIGHT:
  case K_DOWN:
  case ' ':
  case 'n':
  case 'j':
    return navigate(navigation_position() + 1, 1);
  case K_LEFT:
  case K_UP:
  case 8:
  case 127:
  case 'p':
  case 'k':
    return navigate(navigation_position() - 1, -1);
  case K_HOME:
    return navigate(0, 1);
  case K_END:
    return navigate(npaths - 1, -1);
  case 't':
    if (!view_can_browse())
      return 0;
    selecting = dragging = 0;
    gallery_press = GALLERY_NONE;
    thumbnails = !thumbnails;
    gallery_reveal(cur);
    view_resize(W, window_h);
    return 1;
  case '+':
  case '=':
    view_zoom(1.5, W / 2., H / 2.);
    return 1;
  case '-':
    view_zoom(1 / 1.5, W / 2., H / 2.);
    return 1;
  case '0':
  case 'f':
    fit = 1;
    px = py = 0;
    return 1;
  case '1':
    fit = 0;
    zoom = 1;
    px = py = 0;
    return 1;
  case 'c':
    return select_tool(VIEW_TOOL_CROP);
  case 'm':
    return select_tool(VIEW_TOOL_PAN);
  case 'd':
    return select_tool(VIEW_TOOL_BRUSH);
  case ',':
  case '.':
    return select_brush((brush_kind + (k == '.' ? 1 : IM_BRUSH_COUNT - 1)) % IM_BRUSH_COUNT);
  case 'a':
    return select_tool(VIEW_TOOL_BLUR);
  case 'x':
    return select_tool(VIEW_TOOL_REDACT);
  case K_BLUR_SMALLER:
  case K_BLUR_LARGER:
    return change_blur_radius(blur_radius + (k == K_BLUR_LARGER ? 1 : -1));
  case '[':
  case ']':
    if (tool == VIEW_TOOL_BLUR)
      return change_blur_radius(blur_radius + (k == ']' ? 1 : -1));
    /* fall through */
  case K_BRUSH_SMALLER:
  case K_BRUSH_LARGER:
    view_set_brush_size(view_brush_size() + (k == ']' || k == K_BRUSH_LARGER ? 1 : -1));
    set_status("Brush size %d px", view_brush_size());
    return 1;
  case 'g':
  case K_BRUSH_COLOR:
    return choose_color(COLOR_BRUSH, 0);
  case K_PALETTE_ADD_MENU:
    view_color_cancel();
    context_palette = palette_index;
    context_revision = view_palette_revision();
    context_swatch = -1;
    return VIEW_ADD_MENU;
  case K_PALETTE_PICK_ADD:
  case K_PALETTE_SAMPLE_ADD:
    if (context_palette != palette_index || context_revision != view_palette_revision())
      return 0;
    return choose_color(COLOR_ADD, k == K_PALETTE_SAMPLE_ADD);
  case K_PALETTE_EDIT:
  case K_PALETTE_SAMPLE_EDIT:
    return choose_color(COLOR_EDIT, k == K_PALETTE_SAMPLE_EDIT);
  case K_PALETTE_DELETE:
    if (!swatch_context_valid())
      return 0;
    if (view_palette_delete(&palette_index, context_swatch, status, sizeof status))
      view_resize(W, window_h);
    context_swatch = context_palette = -1;
    announce_status();
    return 1;
  case K_FAVORITE_ADD:
  case K_FAVORITE_REMOVE:
    if (view_palette_favorite(brush_color, k == K_FAVORITE_ADD, &palette_index, status, sizeof status)) {
      paintbar_page(0);
      view_resize(W, window_h);
    }
    announce_status();
    return 1;
  case K_PALETTE_CREATE:
  case K_PALETTE_ADD:
  case K_PALETTE_REMOVE:
    if (view_palette_edit((ViewPaletteEdit)(k - K_PALETTE_CREATE), &palette_index, brush_color, status, sizeof status))
      view_resize(W, window_h);
    announce_status();
    return 1;
  case '\r':
  case '\n':
    if (area_tool()) {
      cancel_navigation();
      return edit_image('\r');
    }
    return 0;
  case 'r':
  case 'l':
  case 'h':
  case 'v':
    cancel_navigation();
    return pic.p ? edit_image(k) : 0;
  case 'u':
  case K_UNDO:
    return restore_edit(0);
  case 'y':
  case K_REDO:
    return restore_edit(1);
  case K_COPY:
    return VIEW_COPY;
  case '?':
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
    helping = 1;
    help_scroll = 0;
    selecting = dragging = 0;
    return 1;
#else
    return VIEW_HELP;
#endif
  case 'b':
    return VIEW_FULLSCREEN;
  }
  return 0;
}
void view_drag(double dx, double dy) {
  if (helping || painting || !isfinite(dx) || !isfinite(dy))
    return;
  px += dx;
  py += dy;
  constrain();
}
static void image_point(double x, double y, double *u, double *v) {
  double ox, oy, s = scale();
  origin(&ox, &oy);
  *u = (x - ox) / s;
  *v = (y - oy) / s;
}
static void pixel_edge(double x, double y, int *ix, int *iy) {
  double u, v;
  image_point(x, y, &u, &v);
  *ix = (int)fmin(pic.w, fmax(0, floor(u + .5)));
  *iy = (int)fmin(pic.h, fmax(0, floor(v + .5)));
}
static void brush_point(double x, double y, double *u, double *v) {
  image_point(x, y, u, v);
  if (view_brush_size() == 1) {
    *u = floor(*u) + .5;
    *v = floor(*v) + .5;
  }
}
static double event_time(void) {
#ifdef _WIN32
  return (double)GetTickCount64();
#else
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000. + t.tv_nsec / 1e6;
#endif
}

static double brush_pressure(double pressure) { return pen.trackpad ? 2 * pressure / (1 + pressure) : pressure; }

static double pen_width(double pressure, double speed) {
  double velocity = 1 / (1 + 1.4 * speed);
  return pressure < 0 ? pen_min_width + (1 - pen_min_width) * velocity
                      : (.07 + .93 * sqrt(brush_pressure(pressure))) * (.86 + .14 * velocity);
}

static double limit_width_growth(double x, double y, double width) {
  // A widening dab should extend along the stroke without growing back over its starting point.
  return fmin(width, brush.size_factor + 2 * hypot(x - brush.x, y - brush.y) / brush.size);
}

static void velocity_segment(double x, double y, double width) {
  double u, v;
  brush_point(x, y, &u, &v);
  if (pen.trackpad || pen.pressure < 0)
    width = limit_width_growth(u, v, width);
  paint_to(u, v, width);
}

static void replace_initial_dab(double width) {
  finish_stroke(0);
  painting = dragging = 1;
  stroke.revision = revision;
  im_brush_begin(&brush, brush_kind, view_brush_size(), brush_color, brush.seed, brush_x, brush_y);
  paint_to(brush_x, brush_y, width);
}

static void velocity_move(double x, double y, double time, double pressure, int release) {
  double dt = time - pen.time, dx = x - pen.x, dy = y - pen.y;
  if (pen.provisional && pressure >= 0 && !release) {
    pen.pressure = pressure;
    pen.width = pen_width(pressure, 0);
    replace_initial_dab(pen.width);
    if (!painting)
      return;
  }
  if (pressure >= 0 || dx || dy)
    pen.provisional = 0;
  if (pressure < 0 && pen.pressure >= 0)
    pressure = pen.pressure;
  if (!release && pressure < 0 && !dx && !dy) {
    pen.time = pen.tick = time;
    return;
  }
  if (pressure < 0 && !pen.speed && dt > PEN_ONSET_MS) {
    dt = PEN_ONSET_MS;
    pen.time = pen.tick = time - dt;
  }
  if (dt <= 0 || (release && !dx && !dy)) {
    if (dx || dy || release || pressure != pen.pressure) {
      double width = pressure >= 0 ? pen_width(pressure, pen.speed) : pen.width;
      velocity_segment(x, y, release ? fmin(width, pen.width * .25) : width);
      pen.filtered_x = x;
      pen.filtered_y = y;
      pen.width = width;
    }
    pen.tick = time;
  } else {
    double speed = hypot(dx, dy) / (ui_scale * dt);
    if (pressure < 0 && !pen.speed)
      pen.speed = speed;
    // Integrate on a shared time grid to reduce sensitivity to event batching.
    double step = fmax(4., dt / 64);
    while (painting && pen.tick + step > pen.tick && pen.tick + step <= time) {
      pen.tick += step;
      double t = (pen.tick - pen.time) / dt;
      pen.speed += -expm1(-step / 24) * (speed - pen.speed);
      double gain = -expm1(-step * (.061 + .14 * fmin(6., pen.speed)));
      pen.filtered_x += gain * (pen.x + dx * t - pen.filtered_x);
      pen.filtered_y += gain * (pen.y + dy * t - pen.filtered_y);
      double p = pressure >= 0 && pen.pressure >= 0 ? pen.pressure + (pressure - pen.pressure) * t : pressure;
      pen.width += -expm1(-step / 12) * (pen_width(p, pen.speed) - pen.width);
      velocity_segment(pen.filtered_x, pen.filtered_y, pen.width);
    }
    if (release && painting)
      velocity_segment(x, y, fmin(pen.width * .25, pen_width(pressure, pen.speed)));
  }
  pen.x = x;
  pen.y = y;
  pen.time = time;
  pen.pressure = pressure;
}

static void brush_move(double x, double y, double time, double pressure, int release) {
  if (brush_kind == IM_BRUSH_VELOCITY) {
    velocity_move(x, y, time, pressure, release);
    return;
  }
  double u, v;
  brush_point(x, y, &u, &v);
  double previous = pen.pressure;
  if (pen.provisional && pressure >= 0 && !release)
    replace_initial_dab(pressure);
  if (pressure >= 0 || u != brush_x || v != brush_y)
    pen.provisional = 0;
  if (pressure >= 0)
    pen.pressure = pressure;
  if (painting && (u != brush_x || v != brush_y || pen.pressure != previous)) {
    double width = pen.pressure >= 0 ? brush_pressure(pen.pressure) : pen.trackpad ? pen_min_width : 1;
    if (pen.trackpad && release)
      width = fmin(width, brush.size_factor * .25);
    if (pen.trackpad)
      width = limit_width_growth(u, v, width);
    paint_to(u, v, width);
  }
}

static void trackpad_start(pen_point next, double pressure) {
  pen_point first = pen.onset_count ? pen.onset[0] : next;
  pen.awaiting_pressure = 0;
  pen.pressure = pressure;
  pen.speed = hypot(first.x - pen.x, first.y - pen.y) / (ui_scale * fmax(4, first.time - pen.time));
  double width = pen_min_width;
  if (pressure >= 0)
    width = brush_kind == IM_BRUSH_VELOCITY ? pen_width(pressure, pen.speed) : brush_pressure(pressure);
  pen.width = fmax(1. / brush.size, fmin(.42, width));
  paint_to(brush_x, brush_y, pen.width);
  for (int i = 0; i < pen.onset_count && painting; i++) {
    pen_point point = pen.onset[i];
    brush_move(point.x, point.y, point.time, pressure, 0);
  }
}

int view_hover(double x, double y) {
  if (!isfinite(x) || !isfinite(y))
    return 0;
  if (x == hover_x && y == hover_y)
    return 0;
  int shelf_changed = !shelf_detached && view_paint_hover(x, y);
  int ring = tool == VIEW_TOOL_BRUSH && ((hover_y >= 0 && hover_y < H) || (y >= 0 && y < H));
  hover_x = x;
  hover_y = y;
  return !helping && (ring || shelf_changed);
}
int view_paint_context(int floating, double x, double y) {
  previous_swatch = -1;
  context_revision = view_palette_revision();
  context_swatch = view_paint_visible() && !!floating == shelf_detached ? paintbar_hit(x, y) : PAINTBAR_NONE;
  context_palette = palette_index;
  return context_swatch >= 0 && context_swatch < view_palette_at(palette_index)->count;
}
static int paintbar_command(int action) {
  view_color_cancel();
  int repeated = action >= 0 && previous_swatch == action && context_palette == palette_index &&
                 context_revision == view_palette_revision() && event_time() - swatch_click <= 450 &&
                 hypot(shelf_x - swatch_click_x, shelf_y - swatch_click_y) <= 4 * ui_scale;
  previous_swatch = -1;
  if (action == PAINTBAR_ADD)
    return K_PALETTE_ADD_MENU;
  if (action == PAINTBAR_DOCK || action == PAINTBAR_GRIP)
    return K_PAINT_DOCK;
  if (action == PAINTBAR_SWATCH_PREV || action == PAINTBAR_SWATCH_NEXT) {
    paintbar_page(action == PAINTBAR_SWATCH_NEXT ? 1 : -1);
    return 0;
  }
  if (action == PAINTBAR_NONE)
    return 0;
  if (action == PAINTBAR_BRUSH)
    return K_BRUSH_PICKER;
  if (tool != VIEW_TOOL_BRUSH)
    select_tool(VIEW_TOOL_BRUSH);
  if (action == PAINTBAR_BRUSH_PREV || action == PAINTBAR_BRUSH_NEXT)
    view_key(action == PAINTBAR_BRUSH_NEXT ? '.' : ',');
  else if (action == PAINTBAR_PALETTE_PREV || action == PAINTBAR_PALETTE_NEXT) {
    view_color_cancel();
    int count = view_palette_count();
    if (action == PAINTBAR_PALETTE_NEXT)
      palette_index = palette_index + 1 == count ? 0 : palette_index + 1;
    else
      palette_index = palette_index ? palette_index - 1 : count - 1;
    set_status("%s palette", view_palette_at(palette_index)->name);
    paintbar_page(0);
    view_resize(W, window_h);
  } else if (action == PAINTBAR_FAVORITE)
    view_key(view_palette_is_favorite(brush_color) ? K_FAVORITE_REMOVE : K_FAVORITE_ADD);
  else if (action == PAINTBAR_COLOR)
    return K_BRUSH_COLOR;
  else if (action >= 0 && action < view_palette_at(palette_index)->count) {
    context_palette = palette_index;
    context_revision = view_palette_revision();
    context_swatch = action;
    if (repeated)
      return K_PALETTE_EDIT;
    previous_swatch = action;
    swatch_click = event_time();
    swatch_click_x = shelf_x;
    swatch_click_y = shelf_y;
    view_set_brush_color(view_palette_at(palette_index)->colors[action]);
  }
  return 0;
}
int view_paint_visible(void) { return shelf_enabled && tool == VIEW_TOOL_BRUSH; }
int view_paint_detached(void) { return shelf_detached; }
int view_add_anchor(int floating, ViewRect *rect) {
  return rect && view_paint_visible() && !!floating == shelf_detached &&
         paintbar_add_rect(&rect->x, &rect->y, &rect->w, &rect->h);
}
int view_brush_anchor(int floating, double x, double y, ViewRect *rect) {
  (void)x;
  (void)y;
  return rect && view_paint_visible() && !!floating == shelf_detached &&
         paintbar_brush_rect(&rect->x, &rect->y, &rect->w, &rect->h);
}

void view_paint_set_detached(int detached) {
  if (shelf_detached == !!detached)
    return;
  finish_stroke(1);
  stop_swatch_drag();
  shelf_detached = !!detached;
  shelf_capture = shelf_drop = 0;
  shelf_pressed = shelf_scroll_item = PAINTBAR_NONE;
  shelf_x = shelf_y = -1;
  paintbar_detached(shelf_detached);
  view_resize(W, window_h);
}

int view_paint_grip(double x, double y) {
  return view_paint_visible() && !helping && paintbar_hit(x, y) == PAINTBAR_GRIP;
}

int view_paint_dock_target(double x, double y) {
  return view_paint_visible() && shelf_detached && x >= 0 && x < W && y >= fmax(0, H - 84 * ui_scale) && y < window_h;
}

void view_paint_drop_hint(int show) { shelf_drop = shelf_detached && show; }

int view_paint_height(int w, double scale) { return paintbar_measure(w, scale, view_palette_at(palette_index)->count); }

int view_paint_hover(double x, double y) {
  if (!view_paint_visible())
    return 0;
  int old = paintbar_hit(shelf_x, shelf_y);
  shelf_x = x;
  shelf_y = y;
  return old != paintbar_hit(x, y);
}

int view_paint_pointer(int phase, double x, double y) {
  if (!view_paint_visible())
    return 0;
  if (phase == VIEW_POINTER_CANCEL) {
    stop_swatch_drag();
    shelf_capture = 0;
    shelf_pressed = PAINTBAR_NONE;
    shelf_x = shelf_y = -1;
    return 0;
  }
  if (!isfinite(x) || !isfinite(y))
    return 0;
  view_paint_hover(x, y);
  if (shelf_capture) {
    if (shelf_pressed >= 0 && (swatch_drag >= 0 || hypot(x - press_x, y - press_y) >= 4 * ui_scale)) {
      if (swatch_drag < 0)
        paintbar_drag(shelf_pressed, -1, x, y);
      previous_swatch = -1;
      swatch_drag = shelf_pressed;
      int index = paintbar_drop_target(x, y), edge = paintbar_drag_edge(x, y);
      if (edge != swatch_edge) {
        swatch_edge = edge;
        next_page = event_time() + 375;
      }
      paintbar_drag(swatch_drag, index, x, y);
      if (phase == VIEW_POINTER_UP) {
        if (index >= 0 && index != swatch_drag) {
          if (view_palette_move(&palette_index, swatch_drag, index, status, sizeof status))
            view_resize(W, window_h);
          announce_status();
        }
        stop_swatch_drag();
        shelf_capture = 0;
        shelf_pressed = PAINTBAR_NONE;
      }
      return 0;
    }
    if (shelf_pressed == PAINTBAR_SIZE)
      view_set_brush_size(paintbar_size_at(x, IMTOOLS_BRUSH_SIZE_MIN, IMTOOLS_BRUSH_SIZE_MAX));
    if (phase == VIEW_POINTER_UP) {
      int action = shelf_pressed;
      shelf_capture = 0;
      shelf_pressed = PAINTBAR_NONE;
      if (action != PAINTBAR_SIZE && action == paintbar_hit(x, y))
        return paintbar_command(action);
    }
    return 0;
  }
  if ((phase == VIEW_POINTER_DOWN || phase == VIEW_POINTER_PAN_DOWN) && paintbar_over(x, y)) {
    helping = 0;
    if (painting)
      finish_stroke(1);
    shelf_capture = 1;
    press_x = x;
    press_y = y;
    shelf_pressed = paintbar_hit(x, y);
    if (shelf_pressed == PAINTBAR_SIZE) {
      if (tool != VIEW_TOOL_BRUSH)
        select_tool(VIEW_TOOL_BRUSH);
      view_set_brush_size(paintbar_size_at(x, IMTOOLS_BRUSH_SIZE_MIN, IMTOOLS_BRUSH_SIZE_MAX));
    }
  }
  return 0;
}

int view_paint_scroll(double x, double y, double steps) {
  if (!view_paint_visible() || !paintbar_over(x, y) || !isfinite(steps))
    return 0;
  int item = paintbar_wheel_hit(x, y);
  if (item != shelf_scroll_item) {
    shelf_scroll_steps = 0;
    shelf_scroll_item = item;
  }
  shelf_scroll_steps = fmax(-32, fmin(32, shelf_scroll_steps + steps));
  int count = (int)shelf_scroll_steps;
  shelf_scroll_steps -= count;
  if (!count)
    return 1;
  if (swatch_drag >= 0) {
    paintbar_page(count);
    paintbar_drag(swatch_drag, paintbar_drop_target(x, y), x, y);
    return 1;
  }
  if (item == PAINTBAR_SIZE) {
    int size = view_brush_size() - count;
    view_set_brush_size(size < IMTOOLS_BRUSH_SIZE_MIN   ? IMTOOLS_BRUSH_SIZE_MIN
                        : size > IMTOOLS_BRUSH_SIZE_MAX ? IMTOOLS_BRUSH_SIZE_MAX
                                                        : size);
  } else if (item == PAINTBAR_SWATCH_NEXT) {
    paintbar_page(count);
  } else if (item == PAINTBAR_BRUSH || item == PAINTBAR_PALETTE_NEXT) {
    int action = item == PAINTBAR_BRUSH ? (count < 0 ? PAINTBAR_BRUSH_PREV : PAINTBAR_BRUSH_NEXT)
                                        : (count < 0 ? PAINTBAR_PALETTE_PREV : PAINTBAR_PALETTE_NEXT);
    for (int n = abs(count); n; n--)
      paintbar_command(action);
  }
  return 1;
}

int view_pointer_sample(int phase, double x, double y, double time, double pressure) {
  if (helping || !pic.p)
    return 0;
  if (phase == VIEW_POINTER_CANCEL) {
    gallery_press = GALLERY_NONE;
    if (!shelf_detached)
      view_paint_pointer(VIEW_POINTER_CANCEL, -1, -1);
    hover_x = hover_y = -1;
    finish_stroke(0);
    if (selecting)
      reset_selection();
    dragging = 0;
    return 0;
  }
  if (!isfinite(x) || !isfinite(y))
    return 0;
  if (!isfinite(time))
    time = event_time();
  int pressure_down = phase == VIEW_POINTER_PRESSURE_DOWN;
  if (pressure_down)
    phase = VIEW_POINTER_DOWN;
  pressure = isfinite(pressure) && pressure >= 0 ? fmin(1, pressure) : -1;
  view_hover(x, y);
  if (!shelf_detached && shelf_capture)
    return view_paint_pointer(phase, x, y);
  if (gallery_press != GALLERY_NONE) {
    if (phase == VIEW_POINTER_UP) {
      int index = gallery_hit(x, y);
      if (index == gallery_press) {
        if (index == GALLERY_PREVIOUS || index == GALLERY_NEXT)
          gallery_scroll(index == GALLERY_PREVIOUS ? -1 : 1);
        else if (index >= 0)
          navigate(index, 0);
      }
      gallery_press = GALLERY_NONE;
    }
    return 0;
  }
  if (phase == VIEW_POINTER_DOWN || phase == VIEW_POINTER_PAN_DOWN) {
    if (painting)
      finish_stroke(1);
    if (!shelf_detached && paintbar_over(x, y))
      return view_paint_pointer(phase, x, y);
    if (picker.sampling && phase == VIEW_POINTER_DOWN) {
      double u, v;
      image_point(x, y, &u, &v);
      if (x >= 0 && x < W && y >= 0 && y < H && u >= 0 && u < pic.w && v >= 0 && v < pic.h) {
        const uint8_t *pixel = pic.p + ((size_t)(int)v * pic.w + (int)u) * 4;
        view_color_accept((uint32_t)pixel[0] << 24 | (uint32_t)pixel[1] << 16 | (uint32_t)pixel[2] << 8 | pixel[3]);
      }
      return 0;
    }
    if (gallery_over(x, y)) {
      gallery_press = gallery_hit(x, y);
      return 0;
    }
    if (x < 0 || y < 0 || x >= W || y >= H)
      return 0;
    cancel_navigation();
    dragging = 1;
    selecting = 0;
    last_x = x;
    last_y = y;
    if (phase == VIEW_POINTER_PAN_DOWN)
      return 0;
    if (area_tool()) {
      selecting = 1;
      pixel_edge(x, y, &ax, &ay);
      bx = ax;
      by = ay;
    } else if (tool == VIEW_TOOL_BRUSH) {
      if (!(brush_color & 255)) {
        dragging = 0;
        return 0;
      }
      brush_point(x, y, &brush_x, &brush_y);
      if (brush_kind == IM_BRUSH_DITHER) {
        int sx = (int)fmax(0, fmin(pic.w - 1, floor(brush_x)));
        int sy = (int)fmax(0, fmin(pic.h - 1, floor(brush_y)));
        const char *error = color_menu_brush(&dither_options, view_palette_at(palette_index), &pic, sx, sy);
        if (error) {
          set_status("%s", error);
          dragging = 0;
          return 0;
        }
      }
      stroke_seed += 0x9e3779b9u;
      if (im_brush_begin(&brush, brush_kind, view_brush_size(), brush_color, stroke_seed, brush_x, brush_y)) {
        dragging = 0;
        return 0;
      }
      if (make_writable()) {
        edit_failed();
        return 0;
      }
      stroke.revision = revision;
      painting = 1;
      pen.trackpad = pressure_down && (brush_kind == IM_BRUSH_VELOCITY || brush_kind >= IM_BRUSH_BLUR);
      pen.awaiting_pressure = pen.trackpad;
      pen.onset_count = 0;
      pen.provisional = 0;
      pen.pressure = pen.trackpad && pressure == 0 ? -1 : pressure;
      if (pen.trackpad || brush_kind == IM_BRUSH_VELOCITY) {
        pen.x = pen.filtered_x = x;
        pen.y = pen.filtered_y = y;
        pen.tick = pen.time = time;
        pen.speed = 0;
      }
      if (pen.awaiting_pressure)
        return 0;
      if (brush_kind == IM_BRUSH_VELOCITY) {
        pen.provisional = pressure < 0;
        pen.width = pressure < 0 ? pen_min_width : pen_width(pressure, 0);
        paint_to(brush_x, brush_y, pen.width);
      } else {
        pen.provisional = brush_kind >= IM_BRUSH_BLUR && pressure < 0;
        paint_to(brush_x, brush_y, pressure < 0 ? 1 : pressure);
      }
    }
  } else if (dragging) {
    if (painting && (x < 0 || y < 0 || x >= W || y >= H)) {
      double t = 1;
      if (x < 0 || x >= W)
        t = x == last_x ? 0 : ((x < 0 ? 0 : W) - last_x) / (x - last_x);
      if (y < 0 || y >= H)
        t = fmin(t, y == last_y ? 0 : ((y < 0 ? 0 : H) - last_y) / (y - last_y));
      t = fmax(0, fmin(1, t));
      x = last_x + t * (x - last_x);
      y = last_y + t * (y - last_y);
      if (brush_kind == IM_BRUSH_VELOCITY) {
        double last_time = pen.awaiting_pressure && pen.onset_count ? pen.onset[pen.onset_count - 1].time : pen.time;
        time = last_time + t * (time - last_time);
      }
      phase = VIEW_POINTER_UP;
    }
    if (selecting)
      pixel_edge(x, y, &bx, &by);
    else if (painting) {
      int sample = 1;
      if (pen.awaiting_pressure) {
        if (pressure == 0 || phase == VIEW_POINTER_UP)
          pressure = -1;
        // A light sample can start immediately. Check a heavier first sample against the next reading.
        int settled = pressure >= 0 && (pressure <= .12 || pen.pressure >= 0);
        if (!settled && phase == VIEW_POINTER_MOVE && time - pen.time < PEN_ONSET_MS &&
            pen.onset_count < (int)(sizeof pen.onset / sizeof pen.onset[0])) {
          if (pressure >= 0)
            pen.pressure = pressure;
          if (x != last_x || y != last_y)
            pen.onset[pen.onset_count++] = (pen_point){x, y, time};
          last_x = x;
          last_y = y;
          return 0;
        }
        sample = pen.onset_count || x != pen.x || y != pen.y;
        if (pen.pressure >= 0)
          pressure = pressure < 0 ? pen.pressure : fmin(pressure, pen.pressure);
        trackpad_start((pen_point){x, y, time}, pressure);
        time = fmax(time, pen.time);
        if (!sample)
          pen.time = pen.tick = time;
      } else if (pen.trackpad && x == last_x && y == last_y) {
        // Store stationary pressure for the next segment without widening the start or the endpoint.
        if (pressure >= 0 && phase != VIEW_POINTER_UP)
          pen.pressure = pressure;
        if (phase != VIEW_POINTER_UP || brush_kind != IM_BRUSH_VELOCITY) {
          sample = 0;
          pen.time = pen.tick = fmax(time, pen.time);
        }
      }
      if (painting && sample)
        brush_move(x, y, time, pressure, phase == VIEW_POINTER_UP);
    } else
      view_drag(x - last_x, y - last_y);
    last_x = x;
    last_y = y;
    if (phase == VIEW_POINTER_UP) {
      if (painting)
        finish_stroke(1);
      dragging = selecting = 0;
    }
  }
  return 0;
}

int view_pointer(int phase, double x, double y) { return view_pointer_sample(phase, x, y, event_time(), -1); }
void view_zoom(double f, double x, double y) {
  if (helping || painting || !pic.p || !isfinite(f) || f <= 0 || !isfinite(x) || !isfinite(y) ||
      view_controls_over(x, y))
    return;
  int extent = pic.w > pic.h ? pic.w : pic.h;
  // Limit zoom to preserve eight fractional bits in device coordinates along the longest axis.
  double min_scale = 1. / extent, max_scale = ldexp(1., DBL_MANT_DIG - 9) / extent;
  double s = scale(), ns = fmin(max_scale, fmax(min_scale, s * f)), ox, oy;
  if (ns == s)
    return;
  origin(&ox, &oy);
  double u = (x - ox) / s, v = (y - oy) / s;
  px = x - u * ns - (W - pic.w * ns) / 2;
  py = y - v * ns - (H - pic.h * ns) / 2;
  fit = 0;
  zoom = ns;
  constrain();
}

#ifdef _WIN32
typedef wchar_t ExportChar;

static wchar_t *export_path(const char *path) {
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
  if (!n) {
    errno = EINVAL;
    return NULL;
  }
  wchar_t *wide = malloc((size_t)n * sizeof *wide);
  if (wide)
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, n);
  return wide;
}

static int publish_export(const wchar_t *temp, const char *path) {
  wchar_t *dest = export_path(path);
  if (!dest)
    return -1;
  int ok = MoveFileW(temp, dest);
  DWORD error = ok ? 0 : GetLastError();
  free(dest);
  if (!ok)
    errno = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ? EEXIST : EACCES;
  return ok ? 0 : -1;
}
#define remove_export _wremove
#else
typedef char ExportChar;
#define remove_export remove
static int publish_export(const char *temp, const char *path) { return imtools_publish_new(temp, path) ? 0 : -1; }
#endif

static ExportChar *stage_export(const char *path, buf data) {
  static const char suffix[] = ".im-XXXXXX";
  size_t parent = (size_t)(im_basename(path) - path);
#ifdef _WIN32
  if (!parent && path[0] && path[1] == ':')
    parent = 2;
#endif
  char *name = malloc(parent + sizeof suffix);
  if (!name)
    return NULL;
  memcpy(name, path, parent);
  memcpy(name + parent, suffix, sizeof suffix);
#ifdef _WIN32
  ExportChar *temp = export_path(name);
  free(name);
  if (!temp)
    return NULL;
  int fd = _wmktemp_s(temp, wcslen(temp) + 1)
               ? -1
               : _wopen(temp, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
  ExportChar *temp = name;
  int fd = mkstemp(temp);
#endif
  if (fd < 0) {
    free(temp);
    return NULL;
  }
  size_t off = 0;
  int error = 0;
  while (off < data.n) {
    size_t chunk = data.n - off > 1048576 ? 1048576 : data.n - off;
#ifdef _WIN32
    int n = _write(fd, data.p + off, (unsigned)chunk);
#else
    ssize_t n = write(fd, data.p + off, chunk);
#endif
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      error = n ? errno : EIO;
      break;
    }
    off += (size_t)n;
  }
#ifdef _WIN32
  if (_close(fd) && !error)
#else
  if (!error && fchmod(fd, im_create_mode))
    error = errno;
  if (close(fd) && !error)
#endif
    error = errno;
  if (!error)
    return temp;
  remove_export(temp);
  free(temp);
  errno = error;
  return NULL;
}

int view_copy_png(uint8_t **data, size_t *size) {
  *data = NULL;
  *size = 0;
  buf png = {0};
  if (!pic.p || png_enc(&pic, 1, &png)) {
    free(png.p);
    set_status("PNG encoding failed");
    errno = EIO;
    return -1;
  }
  *data = png.p;
  *size = png.n;
  return 0;
}
void view_copy_status(int copied) {
  if (copied) {
    cancel_navigation();
    preserved_revision = revision;
  }
  set_status("%s", copied ? "Image copied" : "Could not copy image");
}

const char *view_format_label(int fmt) {
#define FORMAT_LABEL(id, ext, mime) #id,
  static const char *const labels[] = {IMTOOLS_IMAGE_FORMATS(FORMAT_LABEL)};
#undef FORMAT_LABEL
  return fmt == JPG ? "JPEG" : fmt == WEBP ? "WebP" : fmt == JXL ? "JPEG XL" : labels[fmt];
}

const char *view_export_extension(void) { return fmt_names[export_format]; }

static int export_image(const char *path, int numbered) {
  buf data = {0};
  const char *label = view_format_label(export_format);
  if (!path || (!numbered && !*path)) {
    set_status("Invalid export path");
    errno = EINVAL;
    return -1;
  }
  int extension = numbered ? -1 : fmt_from_ext(im_basename(path));
  if (extension >= 0 && extension != export_format) {
    set_status("Choose a .%s file for %s export", view_export_extension(), label);
    errno = EINVAL;
    return -1;
  }
  wopt options = {.q = export_quality, .effort = export_format == PNG ? 1 : -1};
  if (!pic.p || im_encode(&pic, export_format, &options, &data, NULL)) {
    free(data.p);
    set_status("Cannot encode %s at %dx%d", label, pic.w, pic.h);
    errno = EIO;
    return -1;
  }
  char name[512];
  size_t limit = sizeof name - 1;
  size_t base_length = numbered ? strlen(path) : 0;
#ifndef _WIN32
  if (numbered) {
    long max_name = pathconf(".", _PC_NAME_MAX);
    if (max_name > 0 && (unsigned long)max_name < limit)
      limit = (size_t)max_name;
  }
#endif
  ExportChar *temp = stage_export(numbered ? "" : path, data);
  int result = -1;
  for (int i = 1; temp; i++) {
    if (numbered) {
      char suffix[24];
      size_t length = (size_t)snprintf(suffix, sizeof suffix, ".edited-%d.%s", i, view_export_extension());
      if (length >= limit) {
        set_status("Cannot create export: %s", strerror(ENAMETOOLONG));
        errno = ENAMETOOLONG;
        result = -1;
        break;
      }
      size_t n = base_length < limit - length ? base_length : limit - length;
      while (n && ((unsigned char)path[n] & 0xc0) == 0x80)
        n--;
      if (n)
        memcpy(name, path, n);
      else
        name[n++] = 'i';
      memcpy(name + n, suffix, length + 1);
    }
    result = publish_export(temp, numbered ? name : path);
    if (!numbered || !result || errno != EEXIST || i == 9999)
      break;
  }
  int error = errno;
  if (temp)
    remove_export(temp);
  free(temp);
  free(data.p);
  if (result)
    set_status("Cannot export %s: %s", label, strerror(error));
  else {
    set_status("%s exported", label);
    navigation_index = -1;
    preserved_revision = revision;
  }
  if (numbered && !result) {
    set_status("Saved %.240s", name);
    fputs("im: saved ", stderr);
    im_terminal_path(stderr, name);
    fputc('\n', stderr);
  }
  errno = error;
  return result;
}
int view_export(const char *path) { return export_image(path, 0); }
int view_export_default(void) {
  const char *dest = getenv("IM_VIEW_EXPORT");
  int result = dest && *dest ? view_export(dest) : export_image(im_basename(cur >= 0 ? paths[cur] : "image"), 1);
  if (result) {
    int error = errno;
    fprintf(stderr, "im: %s\n", status);
    errno = error;
  }
  return result;
}

typedef struct {
  const img *src;
  img *dst;
  int block, x0, x1, y0;
} downsample;

static void half_edge(uint8_t *out, const uint8_t *a, const uint8_t *b, const uint8_t *c, const uint8_t *d,
                      uint64_t left, uint64_t right, uint64_t top, uint64_t bottom) {
  uint64_t wa = left * top * a[3], wb = right * top * b[3];
  uint64_t wc = left * bottom * c[3], wd = right * bottom * d[3];
  uint64_t area = (left + right) * (top + bottom), alpha = wa + wb + wc + wd;
  out[3] = (alpha + area / 2) / area;
  for (int i = 0; i < 3; i++)
    out[i] = alpha ? (a[i] * wa + b[i] * wb + c[i] * wc + d[i] * wd + alpha / 2) / alpha : 0;
}

static void half_rows(void *ctx, int y0, int y1) {
  const downsample *d = ctx;
  const img *src = d->src;
  img *dst = d->dst;
  size_t stride = (size_t)src->w * 4;
  int tail_x = (pic.w - 1) % d->block + 1, tail_y = (pic.h - 1) % d->block + 1;
  for (int y = y0 + d->y0; y < y1 + d->y0; y++) {
    const uint8_t *row = src->p + (size_t)y * 2 * stride;
    size_t dy = y * 2 + 1 < src->h ? stride : 0;
    int bottom = y * 2 + 2 == src->h ? tail_y : d->block;
    uint8_t *out = dst->p + ((size_t)y * dst->w + d->x0) * 4;
    for (int x = d->x0; x < d->x1; x++, out += 4) {
      int dx = x * 2 + 1 < src->w ? 4 : 0;
      const uint8_t *a = row + (size_t)x * 8, *b = a + dx, *c = a + dy, *e = c + dx;
      int right = x * 2 + 2 == src->w ? tail_x : d->block;
      if (right != d->block || bottom != d->block) {
        half_edge(out, a, b, c, e, dx ? d->block : tail_x, dx ? right : 0, dy ? d->block : tail_y, dy ? bottom : 0);
        continue;
      }
      unsigned alpha = a[3] + b[3] + c[3] + e[3];
      out[3] = (alpha + 2) / 4;
      if (alpha == 1020) {
        for (int i = 0; i < 3; i++)
          out[i] = (a[i] + b[i] + c[i] + e[i] + 2) / 4;
      } else if (alpha) {
        for (int i = 0; i < 3; i++)
          out[i] = (a[i] * a[3] + b[i] * b[3] + c[i] * c[3] + e[i] * e[3] + alpha / 2) / alpha;
      } else {
        out[0] = out[1] = out[2] = 0;
      }
    }
  }
}

static void update_mips(void) {
  rect dirty = mip_dirty;
  if (dirty.x0 == dirty.x1)
    return;
  const img *src = &pic;
  int block = 1;
  for (int i = 0; i < nlevels; i++, block *= 2) {
    dirty = (rect){dirty.x0 / 2, dirty.y0 / 2, (dirty.x1 + 1) / 2, (dirty.y1 + 1) / 2};
    img *next = &levels[i];
    downsample d = {src, next, block, dirty.x0, dirty.x1, dirty.y0};
    int rows = dirty.y1 - dirty.y0;
    if ((uint64_t)(dirty.x1 - dirty.x0) * rows >= 262144)
      par(rows, half_rows, &d);
    else
      half_rows(&d, 0, rows);
    src = next;
  }
  mip_dirty = (rect){0};
}

static const img *render_source(double s, int *block) {
  const img *src = &pic;
  int level = 0;
  *block = 1;
  if (s < .7071067811865476)
    update_mips();
  while (s * *block < .7071067811865476 && (src->w > 1 || src->h > 1)) {
    img *next = &levels[level];
    if (level == nlevels) {
      if (img_alloc(next, (src->w + 1) / 2, (src->h + 1) / 2))
        break;
      downsample d = {src, next, *block, 0, next->w, 0};
      if ((uint64_t)next->w * next->h >= 262144)
        par(next->h, half_rows, &d);
      else
        half_rows(&d, 0, next->h);
      nlevels++;
    }
    src = next;
    level++;
    *block *= 2;
  }
  return src;
}

static sample render_sample(double p, int n, int linear, double tail) {
  p -= linear ? .5 : 0;
  if (p <= 0)
    return (sample){0, 0};
  if (linear && p > n - 2)
    p = n - 2 + (p - (n - 2)) * tail;
  if (p >= n - 1)
    return (sample){n - 1, 0};
  int index = (int)p;
  return (sample){index, linear ? (int)((p - index) * 256 + .5) : 0};
}

static unsigned checker(int x, int y) { return ((x >> 3) ^ (y >> 3)) & 1 ? 0x99 : 0x66; }

static uint32_t render_pixel(const uint8_t *p, int x, int y) {
  unsigned r = p[0], g = p[1], b = p[2], a = p[3];
  if (a < 255) {
    unsigned bg = checker(x, y) * (255 - a) + 127;
    r = (r * a + bg) / 255;
    g = (g * a + bg) / 255;
    b = (b * a + bg) / 255;
  }
  return r << 16 | g << 8 | b;
}

static uint32_t render_linear(const uint8_t *a, const uint8_t *c, unsigned fx, unsigned fy, int x, int y) {
  const uint8_t *b = a + (fx ? 4 : 0), *d = c + (fx ? 4 : 0);
  unsigned wa = (256 - fx) * (256 - fy), wb = fx * (256 - fy), wc = (256 - fx) * fy, wd = fx * fy;
  unsigned rgb[3];
  if ((a[3] & b[3] & c[3] & d[3]) == 255) {
    for (int i = 0; i < 3; i++)
      rgb[i] = (a[i] * wa + b[i] * wb + c[i] * wc + d[i] * wd + 32768) >> 16;
  } else {
    const unsigned full = 255u * 65536;
    wa *= a[3], wb *= b[3], wc *= c[3], wd *= d[3];
    unsigned bg = checker(x, y) * (full - wa - wb - wc - wd) + full / 2;
    for (int i = 0; i < 3; i++)
      rgb[i] = (a[i] * wa + b[i] * wb + c[i] * wc + d[i] * wd + bg) / full;
  }
  return rgb[0] << 16 | rgb[1] << 8 | rgb[2];
}

static void fill(uint32_t *dst, size_t n, uint32_t color) {
  for (size_t i = 0; i < n; i++)
    dst[i] = color;
}

static void render_navigation_notice(uint32_t *fb, int w, int h) {
  const ViewTheme *theme = view_theme();
  double scale = fmax(1, fmin(ui_scale, fmin(w / 304., h / 78.)));
  int pad = (int)lround(8 * scale), title_h = (int)lround(23 * scale), action_h = (int)lround(19 * scale);
  int preferred = (int)lround(280 * scale), width = w < preferred ? w : preferred;
  int stacked = width < preferred;
  int height = 2 * pad + title_h + action_h * (stacked ? 2 : 1);
  if (width < (int)lround(156 * scale) || height > h)
    return;
  int x = (w - width) / 2, y = (h - height) / 2;
  for (int row = 0; row < height; row++)
    fill(fb + (size_t)(y + row) * w + x, (size_t)width, row == 0 || row == height - 1 ? theme->border : theme->panel);
  struct paint_font font;
  paint_font_open(&font, fb, w, y, height, scale);
  x += pad, width -= 2 * pad, y += pad;
  paint_font_draw(&font, x, y, width, title_h, "Unsaved edits", PAINT_FONT_VALUE, theme->text);
  y += title_h;
  paint_font_draw(&font, x, y, width, action_h, stacked ? "Enter discards" : "Enter discards / Esc cancels",
                  PAINT_FONT_BUTTON, theme->text);
  if (stacked)
    paint_font_draw(&font, x, y + action_h, width, action_h, "Esc cancels", PAINT_FONT_BUTTON, theme->text);
  paint_font_close(&font);
}

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
enum { HELP_LINE_CAP = 160 };

static void help_line(const char **text, const struct paint_font *font, int width, char line[HELP_LINE_CAP]) {
  size_t length = strcspn(*text, "\n");
  if (length >= HELP_LINE_CAP)
    length = HELP_LINE_CAP - 1;
  memcpy(line, *text, length);
  line[length] = 0;
  while (length > 1 && paint_font_width(font, line, PAINT_FONT_CAPTION) > width) {
    size_t space = length;
    while (space && line[space - 1] != ' ')
      space--;
    length = space > 1 ? space - 1 : length / 2;
    line[length] = 0;
  }
  *text += length;
  while (**text == ' ')
    ++*text;
  *text += **text == '\n';
}

static void render_help(uint32_t *fb, int w, int h) {
  const ViewTheme *theme = view_theme();
  fill(fb, (size_t)w * h, theme->panel);
  double scale = fmax(1, fmin(ui_scale, fmin(w / 200., h / 100.)));
  int margin = (int)lround(12 * scale), row_h = (int)lround(19 * scale);
  int width = (int)fmin(w - 2 * margin, lround(680 * scale)), rows = (h - 2 * margin) / row_h;
  if (width < 24 || rows < 1)
    return;
  struct paint_font font;
  paint_font_open(&font, fb, w, 0, h, scale);
  font.left_aligned = 1;
  char line[HELP_LINE_CAP];
  int n = 0;
  for (const char *s = view_help(); *s; n++)
    help_line(&s, &font, width, line);
  if (rows > n)
    rows = n;
  help_scroll = (int)fmax(0, fmin(n - rows, help_scroll));
  const char *s = view_help();
  for (int i = 0; i < help_scroll; i++)
    help_line(&s, &font, width, line);
  int x = (w - width) / 2, y = (h - rows * row_h) / 2;
  for (int i = 0; i < rows; i++, y += row_h) {
    help_line(&s, &font, width, line);
    paint_font_draw(&font, x, y, width, row_h, line, PAINT_FONT_CAPTION, theme->text);
  }
  paint_font_close(&font);
}
#endif

static void raster_bounds(double origin, double extent, int limit, int *start, int *end) {
  *start = (int)fmax(0, fmin(limit, ceil(origin - .5)));
  *end = (int)fmax(0, fmin(limit, ceil(origin + extent - .5)));
  if (*start == *end && origin < limit && origin + extent > 0) {
    *start = (int)fmax(0, fmin(limit - 1, floor(origin + extent / 2)));
    *end = *start + 1;
  }
}

typedef struct {
  uint32_t *fb;
  const img *src;
  const sample *map;
  int w, x0, x1, y0, y1, jobs, linear, selected;
  double ox, oy, step, tail_x, tail_y, left, right, top, bottom;
} render_job;

static void render_rows(void *ctx, int lo, int hi) {
  const render_job *r = ctx;
  int x0 = r->x0, x1 = r->x1, w = r->w, linear = r->linear, selected = r->selected;
  const img *src = r->src;
  const sample *map = r->map;
  double oy = r->oy, ox = r->ox, step = r->step, tail_y = r->tail_y;
  double left = r->left, right = r->right, top = r->top, bottom = r->bottom;
  uint32_t *fb = r->fb;
  const uint32_t edge = view_theme()->accent;
  int rows = r->y1 - r->y0;
  int start = r->y0 + (int)((int64_t)rows * lo / r->jobs);
  int end = r->y0 + (int)((int64_t)rows * hi / r->jobs);
  for (int y = start; y < end; y++) {
    sample sy = render_sample((y + .5 - oy) * step, src->h, linear, tail_y);
    size_t stride = (size_t)src->w * 4;
    const uint8_t *row = src->p + (size_t)sy.index * stride;
    uint32_t *dst = fb + (size_t)y * w;
    if (linear) {
      const uint8_t *below = row + (sy.fraction ? stride : 0);
      for (int x = x0; x < x1; x++) {
        sample sx = map ? map[x - x0] : render_sample((x + .5 - ox) * step, src->w, 1, r->tail_x);
        size_t offset = (size_t)sx.index * 4;
        dst[x] = render_linear(row + offset, below + offset, sx.fraction, sy.fraction, x, y);
      }
    } else if (map) {
      for (int x = x0; x < x1; x++)
        dst[x] = render_pixel(row + (size_t)map[x - x0].index * 4, x, y);
    } else {
      for (int x = x0; x < x1; x++) {
        sample sx = render_sample((x + .5 - ox) * step, src->w, 0, 1);
        dst[x] = render_pixel(row + (size_t)sx.index * 4, x, y);
      }
    }
    if (selected)
      for (int x = x0; x < x1; x++) {
        if (x + .5 < left || x + .5 >= right || y + .5 < top || y + .5 >= bottom)
          dst[x] = (dst[x] >> 1) & 0x7f7f7f;
        else if (x + .5 - left < 1 || right - x - .5 <= 1 || y + .5 - top < 1 || bottom - y - .5 <= 1)
          dst[x] = edge;
      }
  }
}

static void render_canvas(uint32_t *fb, int w, int h, const img *src, int block, ViewRect region) {
  if (h <= 0)
    return;
  int partial = region.w > 0;
  const uint32_t bg = view_theme()->canvas;
  if (!pic.p) {
    fill(fb, (size_t)w * h, bg);
    return;
  }
  double s = scale(), ox, oy, dw = pic.w * s, dh = pic.h * s;
  origin(&ox, &oy);
  int x0, x1, y0, y1;
  raster_bounds(ox, dw, w, &x0, &x1);
  raster_bounds(oy, dh, h, &y0, &y1);
  if (!partial) {
    if (x0 == x1 || y0 == y1) {
      fill(fb, (size_t)w * h, bg);
      return;
    }
    fill(fb, (size_t)y0 * w, bg);
    fill(fb + (size_t)y1 * w, (size_t)(h - y1) * w, bg);
    for (int y = y0; y < y1; y++) {
      uint32_t *row = fb + (size_t)y * w;
      fill(row, (size_t)x0, bg);
      fill(row + x1, (size_t)(w - x1), bg);
    }
  } else {
    if (region.x > x0)
      x0 = region.x;
    if (region.y > y0)
      y0 = region.y;
    if (region.x + region.w < x1)
      x1 = region.x + region.w;
    if (region.y + region.h < y1)
      y1 = region.y + region.h;
    if (x1 <= x0 || y1 <= y0)
      return;
  }
  double step = 1 / (s * block);
  // The final mip texel may cover a partial block. Place its sample at its actual center.
  double tail_x = 2. * block / (block + (pic.w - 1) % block + 1);
  double tail_y = 2. * block / (block + (pic.h - 1) % block + 1);
  int linear = s < 1;
  size_t visible = (size_t)(x1 - x0);
  if (visible > columns_capacity) {
    void *p = realloc(columns, visible * sizeof *columns);
    if (p) {
      columns = p;
      columns_capacity = visible;
    }
  }
  sample *map = columns_capacity >= visible ? columns : NULL;
  if (map)
    for (int x = x0; x < x1; x++)
      map[x - x0] = render_sample((x + .5 - ox) * step, src->w, linear, tail_x);

  int cx, cy, cw, ch, selected = view_selection(&cx, &cy, &cw, &ch);
  double left = ox + cx * s, right = left + cw * s, top = oy + cy * s, bottom = top + ch * s;
  int jobs = 1;
  if (linear && map) {
    size_t pixels = visible * (size_t)(y1 - y0);
    if (pixels >= 3000000)
      jobs = (int)(pixels / 750000);
    if (jobs > 8)
      jobs = 8;
  }
  render_job r = {fb,       src, map, w,    x0,     x1,     y0,   y1,    jobs, linear,
                  selected, ox,  oy,  step, tail_x, tail_y, left, right, top,  bottom};
  if (jobs > 1)
    par(jobs, render_rows, &r);
  else
    render_rows(&r, 0, 1);
  if (shelf_enabled && show_bounds) {
    uint32_t line = view_theme()->border;
    int edge = (int)fmax(1, round(ui_scale));
    for (int i = 0; !partial && i < edge; i++) {
      if (y0 - i > 0)
        fill(fb + (size_t)(y0 - i - 1) * w + x0, visible, line);
      if (y1 + i < h)
        fill(fb + (size_t)(y1 + i) * w + x0, visible, line);
      for (int y = y0; y < y1; y++) {
        uint32_t *row = fb + (size_t)y * w;
        if (x0 - i > 0)
          row[x0 - i - 1] = line;
        if (x1 + i < w)
          row[x1 + i] = line;
      }
    }
    if (selected) {
      int extent = 3 * edge;
      for (int corner = 0; corner < 4; corner++) {
        double x = (corner & 1) ? right : left, y = (corner & 2) ? bottom : top;
        if (x < 0 || x > w || y < 0 || y > h)
          continue;
        int cx = (int)round(x), cy = (int)round(y);
        for (int sy = cy - extent; sy < cy + extent; sy++) {
          if (sy < (partial ? y0 : 0) || sy >= (partial ? y1 : h))
            continue;
          for (int sx = cx - extent; sx < cx + extent; sx++) {
            if (sx < (partial ? x0 : 0) || sx >= (partial ? x1 : w))
              continue;
            int outline = sx < cx - extent + edge || sx >= cx + extent - edge || sy < cy - extent + edge ||
                          sy >= cy + extent - edge;
            fb[(size_t)sy * w + sx] = outline ? 0x202020 : 0xffffff;
          }
        }
      }
    }
  }
}

struct view_saved_pixel {
  uint32_t index, color;
};

static void outline_dot(ViewBacking *b, uint32_t *fb, int w, int h, double dx, double dy) {
  if (dx < 0 || dx >= w || dy < 0 || dy >= h)
    return;
  int x = (int)dx, y = (int)dy;
  uint32_t i = (uint32_t)((size_t)y * w + x);
  if (b) {
    b->saved[b->count++] = (struct view_saved_pixel){i, fb[i]};
    if (y + 1 < h)
      b->saved[b->count++] = (struct view_saved_pixel){i + w, fb[i + w]};
  }
  fb[i] = 0xffffff;
  if (y + 1 < h)
    fb[i + w] = 0x262626;
}

static double outline_radius(void) {
  return picker.sampling ? round(6 * ui_scale) : fmax(2, view_brush_size() * scale() / 2);
}

static void draw_brush_outline(ViewBacking *b, uint32_t *fb, int w, int h) {
  double r = outline_radius();
  if (b) {
    size_t nx = (size_t)fmin(w, 2 * r + 3), ny = (size_t)fmin(h, 2 * r + 3);
    size_t needed = 4 * (nx + ny);
    if (needed > b->capacity) {
      struct view_saved_pixel *saved = needed <= 1048576 ? realloc(b->saved, needed * sizeof *saved) : NULL;
      if (saved) {
        b->saved = saved;
        b->capacity = needed;
      } else {
        b->scene = 0;
        b = NULL;
      }
    }
  }
  if (picker.sampling) {
    for (int i = 2; i <= r; i++) {
      outline_dot(b, fb, w, h, hover_x - i, hover_y);
      outline_dot(b, fb, w, h, hover_x + i, hover_y);
      outline_dot(b, fb, w, h, hover_x, hover_y - i);
      outline_dot(b, fb, w, h, hover_x, hover_y + i);
    }
    return;
  }
  for (int x = (int)fmax(0, floor(hover_x - r)); x < w && x <= hover_x + r; x++) {
    double dx = x - hover_x, dy = sqrt(fmax(0, (r - dx) * (r + dx)));
    outline_dot(b, fb, w, h, x, hover_y - dy);
    outline_dot(b, fb, w, h, x, hover_y + dy);
  }
  for (int y = (int)fmax(0, floor(hover_y - r)); y < h && y <= hover_y + r; y++) {
    double dy = y - hover_y, dx = sqrt(fmax(0, (r - dy) * (r + dy)));
    outline_dot(b, fb, w, h, hover_x - dx, y);
    outline_dot(b, fb, w, h, hover_x + dx, y);
  }
}

static uint64_t draw_shelf(uint32_t *fb, int w, int h) {
  return paintbar_draw(fb, w, h, im_brush_name(brush_kind), view_brush_size(), IMTOOLS_BRUSH_SIZE_MIN,
                       IMTOOLS_BRUSH_SIZE_MAX, brush_color, view_palette_at(palette_index), shelf_x, shelf_y,
                       shelf_pressed, tool == VIEW_TOOL_BRUSH, view_palette_is_favorite(brush_color));
}

void view_paint_render(uint32_t *fb, int w, int h, double scale) {
  if (!fb || !view_paint_visible() || !shelf_detached || !view_framebuffer_bytes(w, h))
    return;
  int used = paintbar_layout(w, h, scale, view_palette_at(palette_index)->count);
  if (used < 0 || used > h) {
    fill(fb, (size_t)w * h, view_theme()->panel);
    return;
  }
  fill(fb, (size_t)w * (h - used), view_theme()->panel);
  draw_shelf(fb, w, h);
}

static void draw_dock_hint(uint32_t *fb, int w, int h) {
  static const char label[] = "Dock paint controls";
  int unit = (int)lround(ui_scale), height = 32 * unit;
  if (height > h)
    return;
  fill(fb + (size_t)(h - height) * w, (size_t)height * w, view_theme()->panel);
  fill(fb + (size_t)(h - height) * w, (size_t)unit * w, view_theme()->accent);
  struct paint_font font;
  paint_font_open(&font, fb, w, h - height, height, ui_scale);
  paint_font_draw(&font, 0, h - height + unit, w, height - unit, label, PAINT_FONT_BUTTON, view_theme()->text);
  paint_font_close(&font);
}

static uint64_t current_canvas_scene(void) {
  int x, y, w, h;
  int selected = view_selection(&x, &y, &w, &h);
  const ViewTheme *theme = view_theme();
  double geometry[] = {W,
                       H,
                       scale(),
                       px,
                       py,
                       selected,
                       x,
                       y,
                       w,
                       h,
                       theme->canvas,
                       theme->accent,
                       theme->border,
                       shelf_enabled && show_bounds,
                       ui_scale,
                       pic.w,
                       pic.h,
                       canvas_block,
                       pic.p != NULL};
  static double previous[sizeof geometry / sizeof *geometry];
  if (memcmp(previous, geometry, sizeof geometry)) {
    memcpy(previous, geometry, sizeof geometry);
    canvas_scene++;
  }
  return canvas_scene;
}

ViewRect view_canvas_damage(const ViewPresentation *before, const ViewPresentation *after) {
  if (before->content == after->content || after->canvas_h <= 0)
    return (ViewRect){0};
  if (after->scene != canvas_scene || after->content > canvas_content || before->content > after->content ||
      canvas_content - before->content > CANVAS_JOURNAL_SIZE)
    return (ViewRect){0, 0, after->w, after->canvas_h};

  rect area = {0};
  for (uint64_t i = before->content; i < after->content; i++)
    expand(&area, canvas_journal[i % CANVAS_JOURNAL_SIZE]);

  double ox, oy, s = scale();
  origin(&ox, &oy);
  int block = canvas_block;
  double unit = s * block, pad = s < 1 ? .5 : 0;
  // The edited texels cover whole mip blocks. Linear samples can also reach a neighboring block.
  double left = ox + (area.x0 / block - pad) * unit, right = ox + ((area.x1 - 1) / block + 1. + pad) * unit;
  double top = oy + (area.y0 / block - pad) * unit, bottom = oy + ((area.y1 - 1) / block + 1. + pad) * unit;
  int x0, x1, y0, y1;
  raster_bounds(ox, pic.w * s, after->w, &x0, &x1);
  raster_bounds(oy, pic.h * s, after->canvas_h, &y0, &y1);
  x0 = (int)fmin(x1, fmax(x0, floor(left - .5)));
  x1 = (int)fmax(x0, fmin(x1, ceil(right + .5)));
  y0 = (int)fmin(y1, fmax(y0, floor(top - .5)));
  y1 = (int)fmax(y0, fmin(y1, ceil(bottom + .5)));
  return (ViewRect){x0, y0, x1 - x0, y1 - y0};
}

void view_backing_close(ViewBacking *b) {
  free(b->saved);
  free(b->notice_pixels);
  *b = (ViewBacking){0};
}

static void presentation_cursor(ViewPresentation *p) {
  if (tool != VIEW_TOOL_BRUSH || shelf_capture || dragging || hover_x < 0 || hover_x >= W || hover_y < 0 ||
      hover_y >= H)
    return;
  double r = outline_radius();
  int x = (int)fmax(0, floor(hover_x - r)), y = (int)fmax(0, floor(hover_y - r));
  int right = (int)fmin(W, ceil(hover_x + r) + 1), bottom = (int)fmin(H, ceil(hover_y + r) + 2);
  p->cursor = (ViewRect){x, y, right - x, bottom - y};
  p->cursor_x = hover_x;
  p->cursor_y = hover_y;
  p->cursor_size = picker.sampling ? -1 : view_brush_size();
}

int view_hover_damage(double x, double y, ViewRect damage[VIEW_DAMAGE_MAX]) {
  ViewPresentation old = {.scene = 1, .w = W, .h = window_h, .canvas_h = H};
  ViewPresentation next = old;
  if (!shelf_detached)
    old.shelf = (uint64_t)paintbar_hit(shelf_x, shelf_y);
  presentation_cursor(&old);
  if (!view_hover(x, y))
    return 0;
  if (!shelf_detached)
    next.shelf = (uint64_t)paintbar_hit(shelf_x, shelf_y);
  presentation_cursor(&next);
  return view_presentation_damage(&old, &next, damage);
}

static ViewNotice presentation_notice(ViewPresentation *p) {
  p->notice = (ViewRect){0};
  p->notice_generation = 0;
  p->notice_theme = 0;
  if (!shelf_enabled || helping || painting || dragging || selecting || shelf_capture || shelf_drop ||
      navigation_index >= 0)
    return (ViewNotice){0};
  ViewNotice notice = view_feedback_notice();
  p->notice = view_feedback_draw(NULL, p->w, p->canvas_h, ui_scale, notice);
  if (p->notice.w > 0) {
    p->notice_generation = notice.generation;
    p->notice_theme = view_theme_revision();
  }
  return notice;
}

int view_current_damage(const ViewPresentation *shown, int w, int h, ViewRect damage[VIEW_DAMAGE_MAX]) {
  view_resize(w, h);
  ViewPresentation next = {.w = w,
                           .h = h,
                           .canvas_h = H,
                           .content = canvas_content,
                           .gallery = thumbnails && npaths > 1,
                           .shelf = view_paint_visible() && !shelf_detached ? draw_shelf(NULL, w, h) : 0};
  if (!helping && !shelf_drop && navigation_index < 0) {
    int block = canvas_block;
    double s = scale();
    // A partial draw cannot predict whether a previous mip allocation failure will recover.
    if (!pic.p || H <= 0 || s * block >= .7071067811865476 || ((pic.w - 1) / block == 0 && (pic.h - 1) / block == 0))
      next.scene = current_canvas_scene();
  }
  presentation_cursor(&next);
  presentation_notice(&next);
  return view_presentation_damage(shown, &next, damage);
}

int view_notice_damage(const ViewPresentation *shown, ViewRect damage[VIEW_DAMAGE_MAX]) {
  ViewPresentation old = *shown;
  old.gallery = 0;
  ViewPresentation next = old;
  next.w = W;
  next.h = window_h;
  next.canvas_h = H;
  presentation_notice(&next);
  if (!old.notice.w && !next.notice.w)
    return 0;
  if (!shown->scene || shown->w != W || shown->h != window_h || shown->canvas_h != H)
    return -1;
  return view_presentation_damage(&old, &next, damage);
}

static void transfer_notice(ViewBacking *b, uint32_t *fb, int w, ViewRect r, int save) {
  size_t row_bytes = (size_t)r.w * sizeof *fb;
  for (int y = 0; y < r.h; y++) {
    uint32_t *row = fb + (size_t)(r.y + y) * w + r.x;
    uint32_t *saved = b->notice_pixels + (size_t)y * r.w;
    if (save)
      memcpy(saved, row, row_bytes);
    else
      memcpy(row, saved, row_bytes);
  }
}

static void save_notice(ViewBacking *b, uint32_t *fb, int w, ViewRect r) {
  size_t count = (size_t)r.w * r.h;
  if (b->notice_capacity < count) {
    uint32_t *pixels = realloc(b->notice_pixels, count * sizeof *pixels);
    if (!pixels) {
      b->scene = 0;
      return;
    }
    b->notice_pixels = pixels;
    b->notice_capacity = count;
  }
  transfer_notice(b, fb, w, r, 1);
}

void view_render_backing(ViewBacking *b, uint32_t *fb, int w, int h) {
  if (!fb || !view_framebuffer_bytes(w, h))
    return;
  view_resize(w, h);
  ViewPresentation rendered = {.w = w, .h = h, .canvas_h = H, .gallery = thumbnails && npaths > 1};
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
  if (helping) {
    if (b) {
      b->scene = 0;
      b->rendered = rendered;
    }
    render_help(fb, w, h);
    return;
  }
#endif
  gallery_draw(fb, w, h, paths, cur, !revision && pic.p ? &pic : NULL);
  int block = 1;
  const img *source = pic.p && H > 0 ? render_source(scale(), &block) : &pic;
  canvas_block = block;
  uint64_t scene = b && !shelf_drop && navigation_index < 0 ? current_canvas_scene() : 0;
  rendered.scene = scene;
  rendered.content = canvas_content;
  presentation_cursor(&rendered);
  ViewNotice notice = presentation_notice(&rendered);
  int retain_notice = 0;
  int retained = scene && b->scene == scene && b->frame == fb && b->rendered.w == w && b->rendered.h == h;
  if (retained) {
    ViewRect region = view_canvas_damage(&b->rendered, &rendered);
    retain_notice = rendered.notice.w > 0 && view_same_notice(&b->rendered, &rendered) &&
                    !view_rect_overlap(rendered.notice, b->rendered.cursor) &&
                    !view_rect_overlap(rendered.notice, rendered.cursor) && !view_rect_overlap(rendered.notice, region);
    // Restore the pixels under the toast before restoring the pixels under the cursor.
    if (b->rendered.notice.w > 0 && !retain_notice)
      transfer_notice(b, fb, w, b->rendered.notice, 0);
    while (b->count) {
      struct view_saved_pixel p = b->saved[--b->count];
      fb[p.index] = p.color;
    }
    if (region.w > 0 && region.h > 0)
      render_canvas(fb, w, H, source, block, region);
  } else
    render_canvas(fb, w, H, source, block, (ViewRect){0});
  if (b) {
    b->count = 0;
    b->frame = fb;
    b->scene = scene;
  }
  if (view_paint_visible() && !shelf_detached) {
    rendered.shelf = draw_shelf(retained ? NULL : fb, w, h);
    if (retained && rendered.shelf != b->rendered.shelf)
      rendered.shelf = draw_shelf(fb, w, h);
  } else if (shelf_drop)
    draw_dock_hint(fb, w, H);
  if (rendered.cursor.w > 0)
    draw_brush_outline(scene ? b : NULL, fb, w, H);
  if (rendered.notice.w > 0 && !retain_notice) {
    if (b && b->scene)
      save_notice(b, fb, w, rendered.notice);
    view_feedback_draw(fb, w, H, ui_scale, notice);
  }
  if (navigation_index >= 0)
    render_navigation_notice(fb, w, H);
  if (b)
    b->rendered = rendered;
}

void view_render(uint32_t *fb, int w, int h) { view_render_backing(NULL, fb, w, h); }

#if defined(HAVE_WAYLAND) || defined(HAVE_X11)
static int has_env(const char *k) {
  const char *v = getenv(k);
  return v && *v;
}
#endif
void view_unload(void) {
  stop_swatch_drag();
  view_color_cancel();
  context_swatch = context_palette = -1;
  view_feedback_close();
  view_capture_close();
  color_job_cancel();
  cancel_navigation();
  view_paths_cancel(browse_paths);
  for (int i = 0; i < 2; i++)
    view_task_discard(&browse_slots[i]);
  view_task_discard(&stdin_task);
  view_paths_release(browse_paths);
  browse_paths = NULL;
  stdin_failed = 0;
  gallery_close();
  shelf_enabled = shelf_capture = shelf_detached = shelf_drop = 0;
  paintbar_detached(0);
  paintbar_close();
  view_brush_previews_close();
  shelf_pressed = PAINTBAR_NONE;
  hover_x = hover_y = -1;
  gallery_press = GALLERY_NONE;
  thumbnails = 0;
  ui_scale = 1;
  navigation_index = -1;
  finish_stroke(0);
  discard(pic);
  trim_history(0);
  release_pixels(stdin_pic.p);
  view_task_discard(&color_task);
  color_job = NULL;
  free(columns);
  invalidate();
  pic = stdin_pic = (img){0};
  columns = NULL;
  columns_capacity = 0;
  cur = -1;
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
  helping = 0;
#endif
}

int view(char **p, int n, int terminal, int first) {
  stdin_index = -1;
  stdin_failed = 0;
  for (int i = 0; i < n; i++) {
    if (strcmp(p[i], "-"))
      continue;
    if (stdin_index >= 0) {
      fputs("im: stdin can only be read once\n", stderr);
      return 2;
    }
    stdin_index = i;
  }
  paths = p, npaths = n, handoff = terminal < 0;
  shelf_enabled = terminal != 1 && terminal != 2;
  palette_index = view_palette_default();
  paintbar_page(0);
  if (terminal != 1) {
    if (!(first < 0 ? load(0, 1) : load(first, 0)))
      return 1;
    if (terminal == 2) {
      int status = view_tui();
      view_unload();
      return status;
    }
    if (n > 1)
      browse_paths = view_paths_copy(p, n);
    int r = -1;
#if defined(__APPLE__)
    r = view_cocoa();
#elif defined(_WIN32)
    r = view_win32();
#else
#ifdef HAVE_WAYLAND
    if (has_env("WAYLAND_DISPLAY"))
      r = view_wayland();
#endif
#ifdef HAVE_X11
    if (r < 0 && has_env("DISPLAY"))
      r = view_x11();
#endif
#endif
    if (r >= 0) {
      view_unload();
      return r;
    }
    if (terminal < 0) {
      view_unload();
      fputs("im: no graphical viewer available\n", stderr);
      return 1;
    }
  }
  int current = stdin_pic.p ? stdin_index : cur;
  img loaded = stdin_pic.p ? stdin_pic : pic;
  color_job_cancel();
  // Wait before handing the worker's source pixels to the terminal viewer.
  if (color_job && color_job->source.p == loaded.p)
    color_job_wait(color_task);
  finish_stroke(0);
  trim_history(0);
  if (pic.p == loaded.p)
    pic = (img){0};
  stdin_pic = (img){0};
  view_unload();
  if (first >= 0)
    return view_terminal(p + first, 1, 0, loaded);
  return view_terminal(p, n, current, loaded);
}
