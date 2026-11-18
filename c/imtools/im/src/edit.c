#include "edit.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

int im_edit_color(const char *text, uint32_t *rgba) {
  if (*text == '#')
    text++;
  uint32_t value = 0;
  int n = 0;
  for (; *text && n < 8; text++, n++) {
    unsigned char c = (unsigned char)*text;
    if (c >= '0' && c <= '9')
      value = value * 16 + c - '0';
    else if ((c | 32) >= 'a' && (c | 32) <= 'f')
      value = value * 16 + (c | 32) - 'a' + 10;
    else
      return -1;
  }
  if (*text || (n != 6 && n != 8))
    return -1;
  *rgba = n == 6 ? value << 8 | 255 : value;
  return 0;
}

static int clip_rect(const img *im, int *x, int *y, int *w, int *h) {
  int64_t right = (int64_t)*x + *w, bottom = (int64_t)*y + *h;
  if (*x < 0)
    *x = 0;
  if (*y < 0)
    *y = 0;
  if (right > im->w)
    right = im->w;
  if (bottom > im->h)
    bottom = im->h;
  if (right <= *x || bottom <= *y)
    return 0;
  *w = (int)right - *x;
  *h = (int)bottom - *y;
  return 1;
}

int im_edit_redact(img *im, int x, int y, int w, int h, uint32_t rgba) {
  if (!clip_rect(im, &x, &y, &w, &h))
    return 0;
  const uint8_t color[] = {rgba >> 24, rgba >> 16, rgba >> 8, 255};
  int changed = 0;
  for (int j = y; j < y + h; j++) {
    uint8_t *row = im->p + ((size_t)j * im->w + x) * 4;
    for (int i = 0; i < w; i++, row += 4) {
      changed |= memcmp(row, color, 4) != 0;
      memcpy(row, color, 4);
    }
  }
  return changed;
}

static void blur_update_row(uint32_t (*columns)[4], const uint8_t *row, int w, unsigned sign) {
  for (int i = 0; i < w; i++, row += 4) {
    unsigned a = sign * row[3];
    for (int c = 0; c < 3; c++)
      columns[i][c] += a * row[c];
    columns[i][3] += a;
  }
}

static void blur_slide_rows(uint32_t (*columns)[4], const uint8_t *leave, const uint8_t *enter, int w) {
  if (enter && leave) {
    for (int i = 0; i < w; i++, enter += 4, leave += 4) {
      unsigned a = enter[3], b = leave[3];
      for (int c = 0; c < 3; c++)
        columns[i][c] += a * enter[c] - b * leave[c];
      columns[i][3] += a - b;
    }
  } else if (enter) {
    blur_update_row(columns, enter, w, 1);
  } else if (leave) {
    blur_update_row(columns, leave, w, -1u);
  }
}

static int blur_write_row(uint8_t *row, uint32_t (*columns)[4], int w, int rows, int radius) {
  uint64_t sum[4] = {0};
  int right = radius < w - 1 ? radius + 1 : w, left = 0;
  for (int i = 0; i < right; i++)
    for (int c = 0; c < 4; c++)
      sum[c] += columns[i][c];
  int changed = 0;
  for (int i = 0; i < w; i++, row += 4) {
    uint64_t count = (uint64_t)rows * (right - left), a = sum[3];
    uint8_t out[4] = {0, 0, 0, (a + count / 2) / count};
    if (a)
      for (int c = 0; c < 3; c++)
        out[c] = (sum[c] + a / 2) / a;
    if (memcmp(row, out, 4)) {
      memcpy(row, out, 4);
      changed = 1;
    }
    if (i >= radius) {
      for (int c = 0; c < 4; c++)
        sum[c] -= columns[left][c];
      left++;
    }
    if (right < w) {
      for (int c = 0; c < 4; c++)
        sum[c] += columns[right][c];
      right++;
    }
  }
  return changed;
}

int im_edit_blur(img *im, int x, int y, int w, int h, int radius) {
  if (radius < IMTOOLS_BLUR_RADIUS_MIN || radius > IMTOOLS_BLUR_RADIUS_MAX)
    return -1;
  if (!clip_rect(im, &x, &y, &w, &h) || (w == 1 && h == 1))
    return 0;

  // Each column holds at most (2 * 4096 + 1) alpha-weighted samples.
  uint32_t(*columns)[4];
  if (!img_size_ok(w, h) || (size_t)w > SIZE_MAX / sizeof *columns)
    return -1;

  // Preserve original rows only until they leave the window. The last
  // radius + 1 rows never leave, so their output can overwrite them directly.
  int remaining = h - 1 > radius ? h - 1 - radius : 0;
  int saved_rows = remaining < radius + 1 ? remaining : radius + 1;
  size_t row_bytes = (size_t)w * 4;
  uint8_t *saved = saved_rows ? malloc((size_t)saved_rows * row_bytes) : NULL;
  columns = calloc((size_t)w, sizeof *columns);
  if (!columns || (saved_rows && !saved)) {
    free(columns);
    free(saved);
    return -1;
  }

  size_t stride = (size_t)im->w * 4;
  uint8_t *start = im->p + (size_t)y * stride + (size_t)x * 4;
  int bottom = radius < h - 1 ? radius + 1 : h, top = 0;
  for (int j = 0; j < bottom; j++)
    blur_update_row(columns, start + (size_t)j * stride, w, 1);

  int changed = 0;
  if (!saved_rows) {
    changed = blur_write_row(start, columns, w, h, radius);
    for (int j = 1; j < h; j++) {
      uint8_t *dst = start + (size_t)j * stride;
      if (memcmp(dst, start, row_bytes)) {
        memcpy(dst, start, row_bytes);
        changed = 1;
      }
    }
    free(columns);
    return changed;
  }

  for (int j = 0; j < h; j++) {
    uint8_t *row = start + (size_t)j * stride;
    if (j < remaining)
      memcpy(saved + (size_t)(j % saved_rows) * row_bytes, row, row_bytes);
    changed |= blur_write_row(row, columns, w, bottom - top, radius);
    if (j + 1 == h)
      break;
    const uint8_t *leave = NULL, *enter = NULL;
    if (j >= radius)
      leave = saved + (size_t)(top++ % saved_rows) * row_bytes;
    if (bottom < h)
      enter = start + (size_t)bottom++ * stride;
    blur_slide_rows(columns, leave, enter, w);
  }
  free(columns);
  free(saved);
  return changed;
}

static const char *const blur_names[IM_BLUR_COUNT] = {"Box", "Gaussian", "Motion", "Surface"};

const char *im_blur_name(im_blur_method method) { return (unsigned)method < IM_BLUR_COUNT ? blur_names[method] : NULL; }

int im_blur_parse(const char *name) {
  for (int i = 0; i < IM_BLUR_COUNT; i++) {
    const char *label = blur_names[i], *s = name;
    while (*label && (*label | 32) == (*s | 32)) {
      label++;
      s++;
    }
    if (!*label && !*s)
      return i;
  }
  return -1;
}

enum { BLUR_TAPS = 2 * IM_BLUR_TILE_RADIUS_MAX + 1 };

typedef struct {
  int lo, hi;
  unsigned weight;
} blur_tap;

typedef struct {
  int count;
  unsigned total;
  blur_tap tap[BLUR_TAPS];
} blur_axis;

static int blur_min(int a, int b) { return a < b ? a : b; }

static int blur_sides(int radius) { return radius <= IM_BLUR_TILE_RADIUS_MAX ? radius : 8; }

static unsigned blur_bell(int d, int radius) {
  // Piecewise linear samples of exp(-4.5 * (d / (radius + 1))^2).
  static const unsigned bell[] = {256, 239, 193, 136, 83, 44, 20, 8, 3};
  int t = d * 8, scale = radius + 1, i = t / scale, j = t % scale;
  return (bell[i] * (scale - j) + bell[i + 1] * j + scale / 2) / scale;
}

static blur_axis blur_sample_axis(int before, int after, int radius, int gaussian) {
  // The scaled axis total is at most 66051, so a premultiplied pass fits in uint32_t.
  unsigned scale = 1 + radius / 64;
  blur_axis axis = {.count = 1, .total = gaussian ? (256 + scale / 2) / scale : 1};
  axis.tap[0].weight = axis.total;
  int sides = blur_sides(radius);
  for (int dir = -1; dir <= 1; dir += 2) {
    int limit = dir < 0 ? before : after;
    for (int k = 0; k < sides; k++) {
      int lo = k * radius / sides + 1, hi = (k + 1) * radius / sides;
      if (lo > limit)
        break;
      unsigned weight = 1;
      if (gaussian) {
        weight = (blur_bell((lo + hi) / 2, radius) + scale / 2) / scale;
        if (!weight)
          weight = 1;
      }
      hi = blur_min(hi, limit);
      axis.tap[axis.count++] = dir < 0 ? (blur_tap){-hi, -lo, weight} : (blur_tap){lo, hi, weight};
      axis.total += (hi - lo + 1) * weight;
    }
  }
  return axis;
}

static int blur_tap_offset(blur_tap tap) { return (tap.lo + tap.hi) / 2; }
static unsigned blur_tap_weight(blur_tap tap) { return (tap.hi - tap.lo + 1) * tap.weight; }

static void blur_add_sample(uint64_t sum[4], const uint8_t *pixel, uint64_t weight) {
  uint64_t alpha = pixel[3] * weight;
  for (int c = 0; c < 3; c++)
    sum[c] += pixel[c] * alpha;
  sum[3] += alpha;
}

static void blur_finish_sample(uint8_t out[4], const uint64_t sum[4], uint64_t weight) {
  uint64_t alpha = sum[3];
  out[3] = (alpha + weight / 2) / weight;
  for (int c = 0; c < 3; c++)
    out[c] = alpha ? (sum[c] + alpha / 2) / alpha : 0;
}

static unsigned blur_range_weight(const uint8_t *a, const uint8_t *b) {
  // Measure edges in premultiplied RGBA so hidden RGB cannot steer the filter.
  int distance = abs((int)a[3] - b[3]) * 255;
  for (int c = 0; c < 3; c++) {
    int delta = abs(a[c] * a[3] - b[c] * b[3]);
    if (delta > distance)
      distance = delta;
  }
  int remaining = 48 - (distance + 127) / 255;
  return remaining > 0 ? remaining * remaining : 0;
}

static void blur_sample_grid(uint8_t out[4], int x, int y, const blur_axis *horizontal, const blur_axis *vertical,
                             im_blur_read read, void *ctx) {
  uint64_t sum[4] = {0};
  for (int j = 0; j < vertical->count; j++) {
    blur_tap ty = vertical->tap[j];
    int row = y + blur_tap_offset(ty);
    for (int i = 0; i < horizontal->count; i++) {
      blur_tap tx = horizontal->tap[i];
      const uint8_t *p = read(ctx, x + blur_tap_offset(tx), row);
      blur_add_sample(sum, p, (uint64_t)blur_tap_weight(tx) * blur_tap_weight(ty));
    }
  }
  blur_finish_sample(out, sum, (uint64_t)horizontal->total * vertical->total);
}

static void blur_range_sample(uint64_t sum[4], uint64_t *total, const uint8_t center[4], const uint8_t p[4],
                              blur_tap tap) {
  unsigned weight = blur_tap_weight(tap) * blur_range_weight(center, p);
  blur_add_sample(sum, p, weight);
  *total += weight;
}

static void blur_surface_line(uint8_t out[4], int x, int y, const blur_axis *axis, int horizontal, im_blur_read read,
                              void *ctx) {
  uint8_t center[4];
  memcpy(center, read(ctx, x, y), 4);
  uint64_t sum[4] = {0}, total = 0;
  for (int i = 0; i < axis->count; i++) {
    blur_tap tap = axis->tap[i];
    int d = blur_tap_offset(tap);
    const uint8_t *p = read(ctx, x + (horizontal ? d : 0), y + (horizontal ? 0 : d));
    blur_range_sample(sum, &total, center, p, tap);
  }
  blur_finish_sample(out, sum, total);
}

static void blur_surface_pixel(uint8_t out[4], int x, int y, const blur_axis *horizontal, const blur_axis *vertical,
                               im_blur_read read, void *ctx) {
  uint8_t filtered[BLUR_TAPS][4];
  for (int j = 0; j < vertical->count; j++)
    blur_surface_line(filtered[j], x, y + blur_tap_offset(vertical->tap[j]), horizontal, 1, read, ctx);
  uint64_t sum[4] = {0}, total = 0;
  for (int j = 0; j < vertical->count; j++)
    blur_range_sample(sum, &total, filtered[0], filtered[j], vertical->tap[j]);
  blur_finish_sample(out, sum, total);
}

void im_blur_pixel(uint8_t out[4], int width, int height, int x, int y, int radius, im_blur_method method,
                   im_blur_read read, void *ctx) {
  if (width < 1 || height < 1) {
    memset(out, 0, 4);
    return;
  }
  x = x < 0 ? 0 : blur_min(x, width - 1);
  y = y < 0 ? 0 : blur_min(y, height - 1);
  if (radius < IMTOOLS_BLUR_RADIUS_MIN || radius > IMTOOLS_BLUR_RADIUS_MAX || (unsigned)method >= IM_BLUR_COUNT ||
      (width == 1 && height == 1)) {
    memmove(out, read(ctx, x, y), 4);
    return;
  }
  if (method == IM_BLUR_MOTION) {
    int before = blur_min(x, y), after = blur_min(width - 1 - x, height - 1 - y);
    if (!before && !after) {
      memmove(out, read(ctx, x, y), 4);
      return;
    }
    uint64_t sum[4] = {0};
    int taps = radius <= 32 ? radius : blur_min(radius, 16);
    blur_add_sample(sum, read(ctx, x, y), 1);
    unsigned total = 1;
    for (int dir = -1; dir <= 1; dir += 2) {
      int limit = dir < 0 ? before : after;
      for (int k = 0; k < taps; k++) {
        int lo = k * radius / taps + 1;
        if (lo > limit)
          break;
        int hi = blur_min((k + 1) * radius / taps, limit), d = dir * ((lo + hi) / 2);
        blur_add_sample(sum, read(ctx, x + d, y + d), hi - lo + 1);
        total += hi - lo + 1;
      }
    }
    blur_finish_sample(out, sum, total);
    return;
  }
  int gaussian = method != IM_BLUR_BOX;
  blur_axis horizontal = blur_sample_axis(x, width - 1 - x, radius, gaussian);
  blur_axis vertical = blur_sample_axis(y, height - 1 - y, radius, gaussian);
  if (method == IM_BLUR_SURFACE)
    blur_surface_pixel(out, x, y, &horizontal, &vertical, read, ctx);
  else
    blur_sample_grid(out, x, y, &horizontal, &vertical, read, ctx);
}

typedef struct {
  const uint8_t *start;
  size_t stride;
} blur_source;

static const uint8_t *blur_read_region(void *ctx, int x, int y) {
  const blur_source *src = ctx;
  return src->start + (size_t)y * src->stride + (size_t)x * 4;
}

static int blur_replace_pixel(uint8_t *pixel, const uint8_t out[4]) {
  if (!memcmp(pixel, out, 4))
    return 0;
  memcpy(pixel, out, 4);
  return 1;
}

static int blur_gaussian_region(uint8_t *start, size_t stride, int w, int h, const blur_axis *horizontal,
                                const blur_axis *vertical) {
  enum { COLUMNS = 16 };
  size_t cells = (size_t)w * h;
  uint32_t(*mid)[4] = NULL, (*row_sum)[4] = NULL;
  uint64_t(*col_sum)[COLUMNS][4] = NULL;
  if (cells > SIZE_MAX / sizeof *mid || (size_t)w + 1 > SIZE_MAX / sizeof *row_sum ||
      (size_t)h + 1 > SIZE_MAX / sizeof *col_sum)
    return -1;
  mid = malloc(cells * sizeof *mid);
  row_sum = malloc(((size_t)w + 1) * sizeof *row_sum);
  col_sum = malloc(((size_t)h + 1) * sizeof *col_sum);
  if (!mid || !row_sum || !col_sum) {
    free(mid);
    free(row_sum);
    free(col_sum);
    return -1;
  }
  memset(row_sum[0], 0, sizeof row_sum[0]);
  for (int y = 0; y < h; y++) {
    const uint8_t *p = start + (size_t)y * stride;
    for (int x = 0; x < w; x++, p += 4) {
      uint32_t alpha = p[3];
      for (int c = 0; c < 3; c++)
        row_sum[x + 1][c] = row_sum[x][c] + alpha * p[c];
      row_sum[x + 1][3] = row_sum[x][3] + alpha;
    }
    for (int x = 0; x < w; x++) {
      const blur_axis *axis = &horizontal[x];
      uint32_t sum[4] = {0};
      for (int i = 0; i < axis->count; i++) {
        blur_tap tap = axis->tap[i];
        const uint32_t *lo = row_sum[x + tap.lo], *hi = row_sum[x + tap.hi + 1];
        for (int c = 0; c < 4; c++)
          sum[c] += tap.weight * (hi[c] - lo[c]);
      }
      memcpy(mid[(size_t)y * w + x], sum, sizeof sum);
    }
  }
  free(row_sum);

  memset(col_sum[0], 0, sizeof col_sum[0]);
  int changed = 0;
  for (int left = 0; left < w; left += COLUMNS) {
    int count = blur_min(w - left, COLUMNS);
    for (int y = 0; y < h; y++) {
      const uint32_t(*row)[4] = mid + (size_t)y * w + left;
      for (int x = 0; x < count; x++)
        for (int c = 0; c < 4; c++)
          col_sum[y + 1][x][c] = col_sum[y][x][c] + row[x][c];
    }
    for (int y = 0; y < h; y++) {
      const blur_axis *axis = &vertical[y];
      uint8_t *row = start + (size_t)y * stride + (size_t)left * 4;
      uint64_t sums[COLUMNS][4] = {{0}};
      for (int i = 0; i < axis->count; i++) {
        blur_tap tap = axis->tap[i];
        const uint64_t(*lo)[4] = col_sum[y + tap.lo], (*hi)[4] = col_sum[y + tap.hi + 1];
        for (int x = 0; x < count; x++)
          for (int c = 0; c < 4; c++)
            sums[x][c] += tap.weight * (hi[x][c] - lo[x][c]);
      }
      for (int x = 0; x < count; x++, row += 4) {
        uint8_t out[4];
        blur_finish_sample(out, sums[x], (uint64_t)horizontal[left + x].total * axis->total);
        changed |= blur_replace_pixel(row, out);
      }
    }
  }
  free(col_sum);
  free(mid);
  return changed;
}

static int blur_surface_region(uint8_t *start, size_t stride, int w, int h, const blur_axis *horizontal,
                               const blur_axis *vertical) {
  img img_mid;
  if (img_alloc(&img_mid, w, h))
    return -1;
  blur_source source = {start, stride}, mid = {img_mid.p, (size_t)w * 4};
  for (int j = 0; j < h; j++) {
    uint8_t *row = img_mid.p + (size_t)j * mid.stride;
    for (int i = 0; i < w; i++, row += 4)
      blur_surface_line(row, i, j, horizontal + i, 1, blur_read_region, &source);
  }
  int changed = 0;
  for (int j = 0; j < h; j++) {
    uint8_t *row = start + (size_t)j * stride;
    for (int i = 0; i < w; i++, row += 4) {
      uint8_t out[4];
      blur_surface_line(out, i, j, vertical + j, 0, blur_read_region, &mid);
      changed |= blur_replace_pixel(row, out);
    }
  }
  free(img_mid.p);
  return changed;
}

static int blur_motion_diagonal(uint8_t *start, size_t step, int count, int radius, uint8_t *saved) {
  uint64_t sum[4] = {0};
  int end = blur_min(count, radius + 1), begin = 0;
  for (int i = 0; i < end; i++)
    blur_add_sample(sum, start + (size_t)i * step, 1);
  int changed = 0;
  for (int i = 0; i < count; i++) {
    uint8_t *pixel = start + (size_t)i * step;
    if (i < count - radius - 1)
      memcpy(saved + (size_t)(i % (radius + 1)) * 4, pixel, 4);
    uint8_t out[4];
    blur_finish_sample(out, sum, end - begin);
    if (memcmp(pixel, out, 4)) {
      memcpy(pixel, out, 4);
      changed = 1;
    }
    if (i + 1 == count)
      break;
    if (i >= radius) {
      const uint8_t *p = saved + (size_t)(begin++ % (radius + 1)) * 4;
      for (int c = 0; c < 3; c++)
        sum[c] -= p[c] * p[3];
      sum[3] -= p[3];
    }
    if (end < count)
      blur_add_sample(sum, start + (size_t)end++ * step, 1);
  }
  return changed;
}

static int blur_motion_region(uint8_t *start, size_t stride, int w, int h, int radius) {
  int longest = blur_min(w, h);
  if (longest < 2)
    return 0;
  int saved_count = blur_min(radius + 1, longest - radius - 1);
  uint8_t *saved = saved_count > 0 ? malloc((size_t)saved_count * 4) : NULL;
  if (saved_count > 0 && !saved)
    return -1;
  int changed = 0;
  for (int x = 0; x < w - 1; x++)
    changed |= blur_motion_diagonal(start + (size_t)x * 4, stride + 4, blur_min(w - x, h), radius, saved);
  for (int y = 1; y < h - 1; y++)
    changed |= blur_motion_diagonal(start + (size_t)y * stride, stride + 4, blur_min(w, h - y), radius, saved);
  free(saved);
  return changed;
}

int im_edit_blur_method(img *im, int x, int y, int w, int h, int radius, im_blur_method method) {
  if (method == IM_BLUR_BOX)
    return im_edit_blur(im, x, y, w, h, radius);
  if ((unsigned)method >= IM_BLUR_COUNT || radius < IMTOOLS_BLUR_RADIUS_MIN || radius > IMTOOLS_BLUR_RADIUS_MAX)
    return -1;
  if (!clip_rect(im, &x, &y, &w, &h) || (w == 1 && h == 1))
    return 0;
  if (!img_size_ok(w, h))
    return -1;
  size_t stride = (size_t)im->w * 4;
  uint8_t *start = im->p + (size_t)y * stride + (size_t)x * 4;
  if (method == IM_BLUR_MOTION)
    return blur_motion_region(start, stride, w, h, radius);

  size_t axis_count = (size_t)w + h;
  if (axis_count > SIZE_MAX / sizeof(blur_axis))
    return -1;
  blur_axis *axes = malloc(axis_count * sizeof *axes);
  if (!axes)
    return -1;
  blur_axis *vertical = axes + w;
  for (int i = 0; i < w; i++)
    axes[i] = blur_sample_axis(i, w - 1 - i, radius, 1);
  for (int j = 0; j < h; j++)
    vertical[j] = blur_sample_axis(j, h - 1 - j, radius, 1);
  int changed = method == IM_BLUR_GAUSSIAN ? blur_gaussian_region(start, stride, w, h, axes, vertical)
                                           : blur_surface_region(start, stride, w, h, axes, vertical);
  free(axes);
  return changed;
}

static int clip_axis(double pos, double delta, double min, double max, double *start, double *end) {
  if (delta == 0)
    return pos >= min && pos <= max;
  double a = (min - pos) / delta, b = (max - pos) / delta;
  *start = fmax(*start, fmin(a, b));
  *end = fmin(*end, fmax(a, b));
  return *start <= *end;
}

static void include_disk(double x, double y, double r, double *left, double *right) {
  if (y > r)
    return;
  double half = sqrt((r - y) * (r + y));
  *left = fmin(*left, x - half);
  *right = fmax(*right, x + half);
}

static int swept_spans(int w, int h, double x0, double y0, double x1, double y1, double extent, double r, double skew,
                       double aspect, im_brush_span fn, void *ctx) {
  double dx = x1 - x0, dy = y1 - y0;
  if (!isfinite(dx) || !isfinite(dy))
    return -1;
  double start = 0, end = 1;
  if (!clip_axis(x0, dx, -extent, w + extent, &start, &end) || !clip_axis(y0, dy, -extent, h + extent, &start, &end))
    return 0;
  // Clipping to the expanded image keeps the artificial end caps outside the visible stroke.
  if (end < 1) {
    x1 = fma(end, dx, x0);
    y1 = fma(end, dy, y0);
  }
  if (start > 0) {
    x0 = fma(start, dx, x0);
    y0 = fma(start, dy, y0);
  }
  int top = (int)fmin(h, fmax(0, ceil(fmin(y0, y1) - r / aspect - .5)));
  int bottom = (int)fmin(h, fmax(0, floor(fmax(y0, y1) + r / aspect - .5) + 1));
  x0 += skew * y0;
  x1 += skew * y1;
  y0 *= aspect;
  y1 *= aspect;
  dx = x1 - x0;
  dy = y1 - y0;
  double length = hypot(dx, dy), sx = 0, sy = 0;
  if (length > 0) {
    sx = r * (dy / length);
    sy = -r * (dx / length);
  }
  int changed = 0;
  for (int y = top; y < bottom; y++) {
    double cy = (y + .5) * aspect, left = DBL_MAX, right = -DBL_MAX;
    include_disk(x0, fabs(cy - y0), r, &left, &right);
    include_disk(x1, fabs(cy - y1), r, &left, &right);
    if (dy != 0)
      for (int side = -1; side <= 1; side += 2) {
        double t = (cy - (y0 + side * sy)) / dy;
        if (t >= 0 && t <= 1) {
          double edge = x0 + side * sx + t * dx;
          left = fmin(left, edge);
          right = fmax(right, edge);
        }
      }
    double x_offset = skew * (y + .5);
    int lo = (int)fmin(w, fmax(0, ceil(left - x_offset - .5)));
    int hi = (int)fmin(w, fmax(0, floor(right - x_offset - .5) + 1));
    if (lo < hi) {
      int result = fn(ctx, y, lo, hi);
      if (result < 0)
        return -1;
      changed |= result;
    }
  }
  return changed;
}

int im_edit_brush_spans(int w, int h, double x0, double y0, double x1, double y1, int size, im_brush_span fn,
                        void *ctx) {
  if (size < IMTOOLS_BRUSH_SIZE_MIN || size > IMTOOLS_BRUSH_SIZE_MAX || !isfinite(x0) || !isfinite(y0) ||
      !isfinite(x1) || !isfinite(y1))
    return -1;
  return swept_spans(w, h, x0, y0, x1, y1, size / 2., size / 2., 0, 1, fn, ctx);
}

int im_edit_brush_pixel(uint8_t *dst, const uint8_t *base, uint32_t rgba) {
  const uint8_t color[] = {rgba >> 24, rgba >> 16, rgba >> 8, rgba};
  if (!color[3])
    return 0;
  uint8_t out[4];
  if (color[3] == 255 || base[3] == 0) {
    memcpy(out, color, 4);
  } else {
    unsigned front = color[3] * 255, back = base[3] * (255 - color[3]);
    unsigned alpha = front + back;
    for (int c = 0; c < 3; c++)
      out[c] = (color[c] * front + base[c] * back + alpha / 2) / alpha;
    out[3] = (alpha + 127) / 255;
  }
  if (!memcmp(dst, out, 4))
    return 0;
  memcpy(dst, out, 4);
  return 1;
}

typedef struct {
  img *im;
  uint32_t rgba;
} paint;

static int paint_span(void *ctx, int y, int left, int right) {
  const paint *stroke = ctx;
  uint8_t *p = stroke->im->p + ((size_t)y * stroke->im->w + left) * 4;
  int changed = 0;
  for (int x = left; x < right; x++, p += 4)
    changed |= im_edit_brush_pixel(p, p, stroke->rgba);
  return changed;
}

int im_edit_stroke(img *im, double x0, double y0, double x1, double y1, int size, uint32_t rgba) {
  paint stroke = {im, rgba};
  return im_edit_brush_spans(im->w, im->h, x0, y0, x1, y1, size, paint_span, &stroke);
}

static const char *const brush_names[IM_BRUSH_COUNT] = {
    [IM_BRUSH_ROUND] = "Round",       [IM_BRUSH_SOFT] = "Soft",         [IM_BRUSH_CHISEL] = "Chisel",
    [IM_BRUSH_SPRAY] = "Spray",       [IM_BRUSH_FLUID] = "Fluid",       [IM_BRUSH_PENCIL] = "Pencil",
    [IM_BRUSH_MARKER] = "Marker",     [IM_BRUSH_ERASER] = "Eraser",     [IM_BRUSH_VELOCITY] = "Velocity",
    [IM_BRUSH_DITHER] = "Dither",     [IM_BRUSH_BLUR] = "Blur",         [IM_BRUSH_RIBBON] = "Ribbon",
    [IM_BRUSH_CHARCOAL] = "Charcoal", [IM_BRUSH_CONFETTI] = "Confetti",
};

const char *im_brush_name(im_brush_kind kind) { return (unsigned)kind < IM_BRUSH_COUNT ? brush_names[kind] : NULL; }

int im_brush_parse(const char *name) {
  if (!name)
    return -1;
  for (int i = 0; i < IM_BRUSH_COUNT; i++) {
    const char *label = brush_names[i], *s = name;
    while (*label) {
      int a = *s >= 'A' && *s <= 'Z' ? *s + 'a' - 'A' : *s;
      int b = *label >= 'A' && *label <= 'Z' ? *label + 'a' - 'A' : *label;
      if (a != b)
        break;
      label++;
      s++;
    }
    if (!*s && !*label)
      return i;
  }
  return -1;
}

int im_brush_begin(im_brush *brush, im_brush_kind kind, int size, uint32_t rgba, uint32_t seed, double x, double y) {
  if ((unsigned)kind >= IM_BRUSH_COUNT || size < IMTOOLS_BRUSH_SIZE_MIN || size > IMTOOLS_BRUSH_SIZE_MAX ||
      !isfinite(x) || !isfinite(y))
    return -1;
  *brush = (im_brush){
      .kind = kind,
      .size = size,
      .rgba = rgba,
      .seed = seed,
      .random = seed ? seed : 0x91e10da5u,
      .x = x,
      .y = y,
      .wet = {rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255},
  };
  return 0;
}

static uint32_t brush_opacity(uint32_t rgba, unsigned coverage) {
  return (rgba & 0xffffff00u) | (((rgba & 255) * coverage + 127) / 255);
}

int im_brush_pixel(uint8_t *dst, const uint8_t *base, uint32_t rgba, uint8_t coverage, im_brush_mode mode) {
  rgba = brush_opacity(rgba, coverage);
  if (mode != IM_BRUSH_ERASE)
    return im_edit_brush_pixel(dst, mode == IM_BRUSH_BUILD_UP ? dst : base, rgba);
  if (!base[3] || !(rgba & 255))
    return 0;
  uint8_t alpha = (base[3] * (255 - (rgba & 255)) + 127) / 255;
  uint8_t out[4] = {0, 0, 0, alpha};
  if (alpha)
    memcpy(out, base, 3);
  if (!memcmp(dst, out, 4))
    return 0;
  memcpy(dst, out, 4);
  return 1;
}

typedef struct {
  im_brush *brush;
  const img *im;
  im_brush_paint fn;
  void *ctx;
  uint32_t rgba;
  im_brush_mode mode;
} brush_draw;

static int solid_span(void *ctx, int y, int left, int right) {
  const brush_draw *draw = ctx;
  return draw->fn(draw->ctx, y, left, right, NULL, draw->rgba, draw->mode);
}

static uint32_t brush_hash(uint32_t value) {
  value = (value ^ (value >> 16)) * 0x7feb352du;
  value = (value ^ (value >> 15)) * 0x846ca68bu;
  return value ^ (value >> 16);
}

static int pencil_span(void *ctx, int y, int left, int right) {
  const brush_draw *draw = ctx;
  uint8_t coverage[256];
  uint32_t row = draw->brush->seed ^ (uint32_t)y * 0x9e3779b9u;
  int changed = 0;
  while (left < right) {
    int count = right - left < (int)sizeof coverage ? right - left : (int)sizeof coverage;
    for (int i = 0; i < count; i++) {
      uint32_t grain = brush_hash(row ^ (uint32_t)(left + i) * 0x85ebca6bu);
      coverage[i] = 36 + (grain >> 24) * 4 / 5;
      if ((grain & 15) < 3 && draw->brush->size > 2)
        coverage[i] /= 6;
    }
    int result = draw->fn(draw->ctx, y, left, left + count, coverage, draw->rgba, draw->mode);
    if (result < 0)
      return -1;
    changed |= result;
    left += count;
  }
  return changed;
}

static int marker_spans(brush_draw *draw, double x0, double y0, double x1, double y1) {
  int w = draw->im->w, h = draw->im->h;
  double dx = x1 - x0, dy = y1 - y0;
  double rx = fmax(.5, draw->brush->size * .20), ry = draw->brush->size / 2.;
  if (fmax(x0, x1) < -rx || fmin(x0, x1) > w + rx)
    return 0;
  int top = (int)fmin(h, fmax(0, ceil(fmin(y0, y1) - ry - .5)));
  int bottom = (int)fmin(h, fmax(0, floor(fmax(y0, y1) + ry - .5) + 1));
  draw->rgba = brush_opacity(draw->rgba, 94);
  int changed = 0;
  for (int y = top; y < bottom; y++) {
    double start = 0, end = 1;
    if (!clip_axis(y0, dy, y + .5 - ry, y + .5 + ry, &start, &end))
      continue;
    double a = fma(start, dx, x0), b = fma(end, dx, x0);
    int left = (int)fmin(w, fmax(0, ceil(fmin(a, b) - rx - .5)));
    int right = (int)fmin(w, fmax(0, floor(fmax(a, b) + rx - .5) + 1));
    if (left < right) {
      int result = solid_span(draw, y, left, right);
      if (result < 0)
        return -1;
      changed |= result;
    }
  }
  return changed;
}

static double brush_random(im_brush *brush) {
  uint32_t value = brush->random;
  value ^= value << 13;
  value ^= value >> 17;
  value ^= value << 5;
  brush->random = value;
  return value * (1. / 4294967296.);
}

static int spray_dab(brush_draw *draw, double x, double y) {
  im_brush *brush = draw->brush;
  int w = draw->im->w, h = draw->im->h, count = 7 + brush->size / 4;
  double radius = brush->size / 2.;
  int changed = 0;
  for (int i = 0; i < count; i++) {
    double dx, dy;
    do {
      dx = 2 * brush_random(brush) - 1;
      dy = 2 * brush_random(brush) - 1;
    } while (dx * dx + dy * dy > 1);
    double u = x + dx * radius, v = y + dy * radius;
    draw->rgba = brush_opacity(brush->rgba, 65 + (unsigned)(151 * brush_random(brush)));
    int size = 1 + (int)(brush->size / 128. * brush_random(brush));
    int result = 0;
    if (size > 1)
      result = im_edit_brush_spans(w, h, u, v, u, v, size, solid_span, draw);
    else if (u >= 0 && u < w && v >= 0 && v < h)
      result = solid_span(draw, (int)v, (int)u, (int)u + 1);
    if (result < 0)
      return -1;
    changed |= result;
  }
  return changed;
}

static void pickup(const img *im, double x, double y, unsigned sample[4]) {
  if (x < 0 || x >= im->w || y < 0 || y >= im->h)
    return;
  const uint8_t *p = im->p + ((size_t)(int)y * im->w + (int)x) * 4;
  for (int c = 0; c < 3; c++)
    sample[c] += p[c] * p[3];
  sample[3] += p[3];
}

static uint32_t fluid_color(im_brush *brush, const img *im, double x, double y, double ux, double uy) {
  unsigned sample[4] = {0};
  double ahead = brush->size * .22, side = brush->size * .19;
  pickup(im, x, y, sample);
  if (ux || uy) {
    pickup(im, x + ux * ahead, y + uy * ahead, sample);
    pickup(im, x + ux * ahead - uy * side, y + uy * ahead + ux * side, sample);
    pickup(im, x + ux * ahead + uy * side, y + uy * ahead - ux * side, sample);
    pickup(im, x + ux * ahead * 2, y + uy * ahead * 2, sample);
  } else {
    pickup(im, x + side, y, sample);
    pickup(im, x - side, y, sample);
    pickup(im, x, y + side, sample);
    pickup(im, x, y - side, sample);
  }
  uint32_t rgba = 0;
  for (int c = 0; c < 3; c++) {
    double pigment = (brush->rgba >> (24 - 8 * c)) & 255;
    double wet = brush->wet[c];
    wet += .22 * (pigment - wet) + (.37 / (5 * 255)) * (sample[c] - wet * sample[3]);
    brush->wet[c] = wet;
    rgba = rgba << 8 | (uint32_t)(wet + .5);
  }
  return rgba << 8 | (brush->rgba & 255);
}

static int wash_dab(brush_draw *draw, double x, double y, double ux, double uy) {
  im_brush *brush = draw->brush;
  double r = brush->size / 2., opacity = 119;
  if (brush->kind == IM_BRUSH_FLUID) {
    brush->flow = .73 * brush->flow + .27 * (brush_random(brush) - .5);
    draw->rgba = fluid_color(brush, draw->im, x, y, ux, uy);
    if (brush->size > 1) {
      x -= uy * r * brush->flow * .42;
      y += ux * r * brush->flow * .42;
      r *= 1 + brush->flow * .27;
    }
    opacity = 158 + 68 * brush->flow;
  }
  int w = draw->im->w, h = draw->im->h;
  int center_x = x >= 0 && x < w ? (int)x : -1;
  int center_y = y >= 0 && y < h ? (int)y : -1;
  unsigned alpha = brush->rgba & 255;
  unsigned visible = (127 + alpha) / alpha;
  if (alpha == 1)
    opacity = fmax(opacity, 160);
  if (brush->size == 1) {
    if (center_x < 0 || center_y < 0)
      return 0;
    uint8_t coverage = (uint8_t)fmax(visible, opacity + .5);
    return draw->fn(draw->ctx, center_y, center_x, center_x + 1, &coverage, draw->rgba, draw->mode);
  }
  int top = (int)fmin(h, fmax(0, ceil(y - r - .5)));
  int bottom = (int)fmin(h, fmax(0, floor(y + r - .5) + 1));
  uint8_t coverage[IMTOOLS_BRUSH_SIZE_MAX * 5 / 4 + 2];
  int changed = 0;
  for (int row = top; row < bottom; row++) {
    double dy = (row + .5 - y) / r, weight = fmax(0, 1 - dy * dy);
    double half = r * sqrt(weight);
    int left = (int)fmin(w, fmax(0, ceil(x - half - .5)));
    int right = (int)fmin(w, fmax(0, floor(x + half - .5) + 1));
    for (int col = left; col < right; col++) {
      double dx = (col + .5 - x) / r, a = fmax(0, weight - dx * dx);
      coverage[col - left] = (uint8_t)(opacity * a * a + .5);
    }
    // Preserve a minimum visible center when the 8-bit alpha rounds down.
    if (row == center_y && center_x >= left && center_x < right && coverage[center_x - left] < visible)
      coverage[center_x - left] = (uint8_t)visible;
    int begin = left;
    while (begin < right && !coverage[begin - left])
      begin++;
    while (begin < right && !coverage[right - left - 1])
      right--;
    if (begin < right) {
      int result = draw->fn(draw->ctx, row, begin, right, coverage + (begin - left), draw->rgba, draw->mode);
      if (result < 0)
        return -1;
      changed |= result;
    }
  }
  return changed;
}

static int brush_dabs(brush_draw *draw, double x0, double y0, double x, double y, double length, int first) {
  im_brush *brush = draw->brush;
  double dx = x - x0, dy = y - y0;
  double spacing = fmax(.7, brush->size * (brush->kind == IM_BRUSH_FLUID ? .14 : .19));
  double next = brush->remaining;
  if (length < next) {
    brush->remaining = next - length;
    return 0;
  }
  brush->remaining = spacing - fmod(length - next, spacing);
  double extent = brush->size * .7 + 2, start = 0, end = 1;
  double width = draw->im->w + extent, height = draw->im->h + extent;
  if (!clip_axis(x0, dx, -extent, width, &start, &end) || !clip_axis(y0, dy, -extent, height, &start, &end))
    return 0;
  double ux = length ? dx / length : 0, uy = length ? dy / length : 0;
  double offset = next - start * length;
  if (offset < 0) {
    offset = fmod(offset, spacing);
    if (offset < 0)
      offset += spacing;
  }
  double visible = fmin((end - start) * length, hypot(width + extent, height + extent));
  double left = fmin(width, fmax(-extent, fma(start, dx, x0)));
  double top = fmin(height, fmax(-extent, fma(start, dy, y0)));
  draw->mode = IM_BRUSH_BUILD_UP;
  int changed = 0;
  for (; offset <= visible; offset += spacing) {
    double cx = fma(ux, offset, left), cy = fma(uy, offset, top);
    int initial = first && start == 0 && offset == 0;
    int result = brush->kind == IM_BRUSH_SPRAY ? spray_dab(draw, cx, cy)
                                               : wash_dab(draw, cx, cy, initial ? 0 : ux, initial ? 0 : uy);
    if (result < 0)
      return -1;
    changed |= result;
  }
  return changed;
}

int im_brush_move(im_brush *brush, const img *im, double x, double y, im_brush_paint fn, void *ctx) {
  if (brush->kind == IM_BRUSH_VELOCITY || brush->kind >= IM_BRUSH_BLUR)
    return im_brush_sample(brush, im, x, y, 1, fn, ctx);
  double x0 = brush->x, y0 = brush->y, length = hypot(x - x0, y - y0);
  if (!isfinite(length) || !im || im->w < 1 || im->h < 1 || !im->p || !fn)
    return -1;
  if ((brush->started && !length) || !(brush->rgba & 255))
    return 0;
  int first = !brush->started;
  brush->x = x;
  brush->y = y;
  brush->started = 1;
  brush_draw draw = {brush, im, fn, ctx, brush->rgba, IM_BRUSH_FROM_BASE};
  double r = brush->size / 2.;
  switch (brush->kind) {
  case IM_BRUSH_CHISEL: {
    double minor = .25, shape = 1 + minor * minor;
    return swept_spans(im->w, im->h, x0, y0, x, y, r, r * minor * sqrt(2 / shape), (1 - minor * minor) / shape,
                       2 * minor / shape, solid_span, &draw);
  }
  case IM_BRUSH_MARKER:
    return marker_spans(&draw, x0, y0, x, y);
  case IM_BRUSH_SOFT:
  case IM_BRUSH_FLUID:
  case IM_BRUSH_SPRAY:
    return brush_dabs(&draw, x0, y0, x, y, length, first);
  case IM_BRUSH_ERASER:
    draw.mode = IM_BRUSH_ERASE;
    break;
  default:
    break;
  }
  im_brush_span span = brush->kind == IM_BRUSH_PENCIL ? pencil_span : solid_span;
  return im_edit_brush_spans(im->w, im->h, x0, y0, x, y, brush->size, span, &draw);
}

typedef struct {
  double x0, y0, x1, y1, r0, r1, length, ux, uy, slope, normal;
  struct {
    double nx, ny, dx, dy;
  } side[2];
} brush_taper;

static void taper_row(const brush_taper *t, int w, double y, double pad, int *left, int *right) {
  double lo = DBL_MAX, hi = -DBL_MAX;
  double r0 = t->r0 + pad, r1 = t->r1 + pad;
  include_disk(t->x0, fabs(y - t->y0), r0, &lo, &hi);
  if (t->length) {
    include_disk(t->x1, fabs(y - t->y1), r1, &lo, &hi);
    for (int i = 0; i < 2; i++) {
      if (!t->side[i].dy)
        continue;
      double along = (y - (t->y0 + r0 * t->side[i].ny)) / t->side[i].dy;
      if (along >= 0 && along <= 1) {
        double x = fma(along, t->side[i].dx, t->x0 + r0 * t->side[i].nx);
        lo = fmin(lo, x);
        hi = fmax(hi, x);
      }
    }
  }
  *left = (int)fmin(w, fmax(0, ceil(lo - .5)));
  *right = (int)fmin(w, fmax(0, floor(hi - .5) + 1));
}

static double taper_ink(const brush_taper *t, double x, double y) {
  double dx = x - t->x0, dy = y - t->y0;
  if (!t->length)
    return t->r0 - hypot(dx, dy);
  double along = dx * t->ux + dy * t->uy;
  double across = fabs(dy * t->ux - dx * t->uy);
  // Locate the coverage-maximizing disk along the stroke axis.
  double nearest = t->normal * along + t->slope * across;
  if (nearest <= 0)
    return t->r0 - hypot(dx, dy);
  if (nearest >= t->length * t->normal)
    return t->r1 - hypot(x - t->x1, y - t->y1);
  return t->r0 + t->slope * along - t->normal * across;
}

static int taper_edge(brush_draw *draw, const brush_taper *t, int y, int left, int right, double feather) {
  uint8_t coverage[128];
  int changed = 0;
  while (left < right) {
    int count = right - left < (int)sizeof coverage ? right - left : (int)sizeof coverage;
    for (int i = 0; i < count; i++) {
      double ink = taper_ink(t, left + i + .5, y + .5);
      ink = feather ? ink / feather : .5 + ink;
      coverage[i] = (uint8_t)(fmin(1., fmax(0., ink)) * 255 + .5);
    }
    int result = draw->fn(draw->ctx, y, left, left + count, coverage, draw->rgba, draw->mode);
    if (result < 0)
      return -1;
    changed |= result;
    left += count;
  }
  return changed;
}

static int taper_spans(brush_draw *draw, double x0, double y0, double x1, double y1, double r0, double r1,
                       double length, int has_previous, double feather) {
  if (!r0 && !r1)
    return 0;
  double dr = r1 - r0;
  if (has_previous && -dr >= length)
    return 0;
  // Keep the preceding disk even when the new endpoint contains the whole taper.
  double inset = feather ? feather : .5, pad = feather ? 0 : .5;
  double old_x = x0, old_y = y0, old_core = has_previous ? r0 - inset : -1;
  if (fabs(dr) >= length) {
    if (r1 >= r0) {
      x0 = x1;
      y0 = y1;
      r0 = r1;
    }
    x1 = x0;
    y1 = y0;
    r1 = r0;
    length = 0;
  }
  int w = draw->im->w, h = draw->im->h;
  if (fmax(x0 + r0, x1 + r1) <= 0 || fmin(x0 - r0, x1 - r1) >= w)
    return 0;
  int top = (int)fmin(h, fmax(0, ceil(fmin(y0 - r0, y1 - r1) - 1)));
  int bottom = (int)fmin(h, fmax(0, floor(fmax(y0 + r0, y1 + r1)) + 1));
  brush_taper t = {.x0 = x0, .y0 = y0, .x1 = x1, .y1 = y1, .r0 = r0, .r1 = r1, .length = length};
  if (length) {
    double dx = x1 - x0, dy = y1 - y0;
    t.ux = dx / length;
    t.uy = dy / length;
    t.slope = dr / length;
    t.normal = sqrt((1 - t.slope) * (1 + t.slope));
    // The two supporting lines touch both end disks.
    for (int i = 0; i < 2; i++) {
      double sign = i ? 1 : -1;
      double nx = -t.slope * t.ux - sign * t.normal * t.uy;
      double ny = -t.slope * t.uy + sign * t.normal * t.ux;
      t.side[i].nx = nx;
      t.side[i].ny = ny;
      t.side[i].dx = dx + dr * nx;
      t.side[i].dy = dy + dr * ny;
    }
  }
  int changed = 0;
  for (int y = top; y < bottom; y++) {
    int left, right, core_left = 0, core_right = 0;
    double cy = y + .5;
    taper_row(&t, w, cy, pad, &left, &right);
    if (left >= right)
      continue;
    if (r0 >= inset && r1 >= inset)
      taper_row(&t, w, cy, -inset, &core_left, &core_right);
    int skip_left = 0, skip_right = 0;
    double dy = fabs(cy - old_y);
    if (dy <= old_core) {
      double half = sqrt((old_core - dy) * (old_core + dy));
      skip_left = (int)fmin(right, fmax(left, ceil(old_x - half - .5)));
      skip_right = (int)fmin(right, fmax(left, floor(old_x + half - .5) + 1));
    }
    if (core_left >= core_right)
      core_left = core_right = left;
    if (skip_left < skip_right) {
      if (core_left >= core_right || skip_left < core_left)
        core_left = skip_left;
      if (skip_right > core_right)
        core_right = skip_right;
    } else
      skip_left = skip_right = core_right;
    const struct {
      int left, right, solid;
    } spans[] = {
        {left, core_left, 0},
        {core_left, skip_left, 1},
        {skip_right, core_right, 1},
        {core_right, right, 0},
    };
    for (size_t i = 0; i < sizeof spans / sizeof *spans; i++) {
      int lo = spans[i].left, hi = spans[i].right;
      if (lo >= hi)
        continue;
      int result = spans[i].solid ? solid_span(draw, y, lo, hi) : taper_edge(draw, &t, y, lo, hi, feather);
      if (result < 0)
        return -1;
      changed |= result;
    }
  }
  return changed;
}

static int studio_point(brush_draw *draw, double x, double y, unsigned amount) {
  if (x < 0 || y < 0 || x >= draw->im->w || y >= draw->im->h)
    return 0;
  unsigned alpha = draw->rgba & 255;
  uint8_t coverage = (uint8_t)fmax(amount, (127 + alpha) / alpha);
  return draw->fn(draw->ctx, (int)y, (int)x, (int)x + 1, &coverage, draw->rgba, draw->mode);
}

static int studio_disk(brush_draw *draw, double x, double y, double radius, unsigned amount, int grain) {
  uint8_t coverage[IMTOOLS_BRUSH_SIZE_MAX + 4];
  int w = draw->im->w, h = draw->im->h;
  int top = (int)fmin(h, fmax(0, ceil(y - radius - .5)));
  int bottom = (int)fmin(h, fmax(0, floor(y + radius - .5) + 1));
  double edge = radius * (grain ? fmax(1, radius * .28) : 1);
  int changed = 0;
  for (int row = top; row < bottom; row++) {
    double dy = row + .5 - y, limit = radius * radius - dy * dy;
    double half = sqrt(fmax(0, limit));
    int left = (int)fmin(w, fmax(0, ceil(x - half - .5)));
    int right = (int)fmin(w, fmax(0, floor(x + half - .5) + 1));
    int first = right, last = left, cell = grain ? left / grain : 0;
    unsigned remaining = grain ? (unsigned)grain - left % grain : 0;
    uint32_t row_seed = grain ? draw->brush->seed ^ (uint32_t)(row / grain) * 0x9e3779b9u : 0;
    uint32_t coarse = brush_hash(row_seed ^ (uint32_t)cell * 0x85ebca6bu);
    for (int col = left; col < right; col++) {
      unsigned pigment = amount;
      if (grain) {
        uint32_t fine = brush_hash(coarse ^ (uint32_t)col * 0x94d049bbu ^ (uint32_t)row * 0x7f4a7c15u);
        unsigned grit = 72 + (coarse >> 26) + (fine >> 25);
        if ((coarse & 7) < 2)
          grit /= 4;
        if ((fine & 15) < 3)
          grit = 0;
        pigment = (pigment * grit + 127) / 255;
        if (!--remaining) {
          coarse = brush_hash(row_seed ^ (uint32_t)++cell * 0x85ebca6bu);
          remaining = (unsigned)grain;
        }
      }
      double dx = col + .5 - x;
      uint8_t ink = (uint8_t)(pigment * fmin(1, fmax(0, (limit - dx * dx) / edge)) + .5);
      coverage[col - left] = ink;
      if (ink) {
        if (first == right)
          first = col;
        last = col + 1;
      }
    }
    if (first < last) {
      int result = draw->fn(draw->ctx, row, first, last, coverage + (first - left), draw->rgba, draw->mode);
      if (result < 0)
        return -1;
      changed |= result;
    }
  }
  return changed;
}

static uint32_t paper_color(uint32_t rgba, uint32_t value) {
  static const uint32_t accents[] = {0xf57378, 0xfcca60, 0x76dbc4, 0x569fef, 0xb877f0, 0xef8fcf, 0xfbf0c8};
  unsigned tone = value & 7;
  if (!tone)
    return rgba;
  uint32_t accent = accents[tone - 1], rgb = 0;
  for (int shift = 24; shift >= 8; shift -= 8) {
    unsigned pigment = (rgba >> shift) & 255;
    unsigned paper = (accent >> (shift - 8)) & 255;
    rgb = rgb << 8 | ((2 * pigment + 3 * paper + 2) / 5);
  }
  return rgb << 8 | (rgba & 255);
}

static int paper_piece(brush_draw *draw, double x, double y, double width, double height, unsigned turn) {
  static const double cosines[] = {1, .7071067811865476, 0, -.7071067811865476};
  static const double sines[] = {0, .7071067811865476, 1, .7071067811865476};
  double c = cosines[turn], s = sines[turn];
  double ry = width * s + height * fabs(c), rx = width * fabs(c) + height * s;
  int w = draw->im->w, h = draw->im->h;
  int top = (int)fmin(h, fmax(0, ceil(y - ry - .5)));
  int bottom = (int)fmin(h, fmax(0, floor(y + ry - .5) + 1));
  int changed = 0;
  for (int row = top; row < bottom; row++) {
    double dy = row + .5 - y, lo = -rx, hi = rx;
    if (!clip_axis(s * dy, c, -width, width, &lo, &hi) || !clip_axis(c * dy, -s, -height, height, &lo, &hi))
      continue;
    int left = (int)fmin(w, fmax(0, ceil(x + lo - .5)));
    int right = (int)fmin(w, fmax(0, floor(x + hi - .5) + 1));
    if (left < right) {
      int result = solid_span(draw, row, left, right);
      if (result < 0)
        return -1;
      changed |= result;
    }
  }
  return changed;
}

static int confetti_dab(brush_draw *draw, double x, double y, double diameter, uint32_t salt) {
  int count = diameter < 8 ? 1 : diameter < 40 ? 3 : 5;
  int changed = 0;
  for (int i = 0; i < count; i++) {
    uint32_t value = brush_hash(salt ^ (uint32_t)i * 0x9e3779b9u);
    draw->rgba = paper_color(draw->brush->rgba, value);
    double dx = ((int)(value >> 24) - 128) / 128.;
    double dy = ((int)((value >> 16) & 255) - 128) / 128.;
    double cx = x + dx * diameter * .29, cy = y + dy * diameter * .29;
    double width = diameter * (.027 + ((value >> 3) & 15) * .004);
    double height = diameter * (.018 + ((value >> 7) & 7) * .004);
    int result = count == 1 || (width < 1 && height < 1)
                     ? studio_point(draw, count == 1 ? x : cx, count == 1 ? y : cy, 255)
                     : paper_piece(draw, cx, cy, fmax(.72, width), fmax(.72, height), (value >> 10) & 3);
    if (result < 0)
      return -1;
    changed |= result;
  }
  return changed;
}

static int studio_dab(brush_draw *draw, double x, double y, double ux, double uy, double factor, uint32_t dab) {
  if (factor <= 0)
    return 0;
  double diameter = fmax(1, draw->brush->size * factor);
  // Subpixel rounding keeps the raster grid stable across equivalent input subdivisions.
  x = round(x * 4096) / 4096;
  y = round(y * 4096) / 4096;
  if (draw->brush->kind == IM_BRUSH_CONFETTI) {
    draw->mode = IM_BRUSH_FROM_BASE;
    return confetti_dab(draw, x, y, diameter, brush_hash(draw->brush->seed ^ dab));
  }
  if (draw->brush->kind == IM_BRUSH_CHARCOAL) {
    unsigned amount = (unsigned)(158 + 97 * factor + .5);
    int grain = 2 + draw->brush->size / 94;
    if (diameter < 3)
      return studio_point(draw, x, y, amount);
    return studio_disk(draw, x, y, diameter / 2, amount, grain);
  }
  if (diameter < 4)
    return studio_point(draw, x, y, 255);
  if (!dab)
    return studio_disk(draw, x, y, fmax(.8, diameter * .17), 255, 0);
  double phase = ((dab % 108) + (draw->brush->seed & 63)) * (6.283185307179586 / 108);
  double offset = sin(phase) * diameter * .28, twist = cos(phase);
  double a = fmax(.8, diameter * (.114 + .047 * twist)), b = fmax(.8, diameter * (.114 - .047 * twist));
  int result = studio_disk(draw, x - uy * offset, y + ux * offset, a, 255, 0);
  if (result < 0)
    return -1;
  int back = studio_disk(draw, x + uy * offset, y - ux * offset, b, 184, 0);
  return back < 0 ? -1 : result | back;
}

static int studio_dabs(brush_draw *draw, double x, double y, double length, double from, double to) {
  im_brush *brush = draw->brush;
  double ratio = brush->kind == IM_BRUSH_RIBBON ? .024 : brush->kind == IM_BRUSH_CHARCOAL ? .25 : .26;
  double spacing = fmax(.65, brush->size * ratio);
  double next = brush->started ? brush->remaining : 0;
  if (!length) {
    if (brush->started)
      return 0;
    brush->remaining = spacing;
    return studio_dab(draw, x, y, 0, 0, to, brush->dab++);
  }
  const double tolerance = 1e-8, cycle = spacing * 4294967296.;

  if (length + tolerance < next) {
    brush->remaining = next - length;
    return 0;
  }
  double dabs = floor(fmod(fmax(0, length - next + tolerance), cycle) / spacing) + 1;
  double extra = fmod(length - next, spacing);
  brush->remaining = extra <= tolerance || spacing - extra <= tolerance ? spacing : spacing - extra;
  uint32_t index = brush->dab;
  brush->dab += (uint32_t)fmod(dabs, 4294967296.);

  double dx = x - brush->x, dy = y - brush->y, extent = brush->size * .6 + 2;
  double width = draw->im->w + extent, height = draw->im->h + extent;
  double start = 0, end = 1;
  if (!clip_axis(brush->x, dx, -extent, width, &start, &end) || !clip_axis(brush->y, dy, -extent, height, &start, &end))
    return 0;
  double ux = dx / length, uy = dy / length;
  double offset = next - start * length;
  if (offset < -tolerance) {
    double skipped = ceil(fmod(-offset - tolerance, cycle) / spacing);
    index += (uint32_t)fmod(skipped, 4294967296.);
    offset = fmod(offset, spacing);
    if (offset < -tolerance)
      offset += spacing;
    if (spacing - offset <= tolerance)
      offset = 0;
  }
  double visible = fmin((end - start) * length, hypot(width + extent, height + extent));
  double left = fmin(width, fmax(-extent, fma(start, dx, brush->x)));
  double top = fmin(height, fmax(-extent, fma(start, dy, brush->y)));
  int changed = 0;
  for (; offset <= visible + tolerance; offset += spacing, index++) {
    double t = fmin(1, fmax(0, start + offset / length));
    double factor = round(fma(t, to - from, from) * 4096) / 4096;
    int result = studio_dab(draw, fma(ux, offset, left), fma(uy, offset, top), ux, uy, factor, index);
    if (result < 0)
      return -1;
    changed |= result;
  }
  return changed;
}

int im_brush_sample(im_brush *brush, const img *im, double x, double y, double size_factor, im_brush_paint fn,
                    void *ctx) {
  if (brush->kind != IM_BRUSH_VELOCITY && brush->kind < IM_BRUSH_BLUR)
    return im_brush_move(brush, im, x, y, fn, ctx);
  double x0 = brush->x, y0 = brush->y, length = hypot(x - x0, y - y0);
  if (!isfinite(length) || !isfinite(size_factor) || !im || im->w < 1 || im->h < 1 || !im->p || !fn)
    return -1;
  size_factor = fmax(0, fmin(size_factor, 1));
  double old_factor = brush->started ? brush->size_factor : size_factor;
  if (!(brush->rgba & 255))
    return 0;
  brush_draw draw = {brush, im, fn, ctx, brush->rgba, IM_BRUSH_MAX_COVERAGE};
  double r = brush->size / 2.;
  int result;
  if (brush->kind == IM_BRUSH_VELOCITY || brush->kind == IM_BRUSH_BLUR) {
    double feather = brush->kind == IM_BRUSH_BLUR ? r * .30 : 0;
    if (feather && brush->size == 1 && !length && !brush->started && size_factor > 0)
      result = studio_point(&draw, x, y, (unsigned)(size_factor * 255 + .5));
    else
      result = taper_spans(&draw, x0, y0, x, y, old_factor * r, size_factor * r, length, brush->started, feather);
  } else {
    result = studio_dabs(&draw, x, y, length, old_factor, size_factor);
  }
  if (result >= 0) {
    brush->started = 1;
    brush->x = x;
    brush->y = y;
    brush->size_factor = size_factor;
  }
  return result;
}

static int apply_brush(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                       im_brush_mode mode) {
  const img *im = ctx;
  uint8_t *p = im->p + ((size_t)y * im->w + left) * 4;
  int changed = 0;
  for (int x = left; x < right; x++, p += 4)
    changed |= im_brush_pixel(p, p, rgba, coverage ? coverage[x - left] : 255, mode);
  return changed;
}

int im_dither_span(uint8_t *dst, const uint8_t *base, const uint8_t *mapped, int pixels, uint8_t opacity) {
  size_t bytes = (size_t)pixels * 4;
  if (!opacity)
    return 0;
  if (opacity == 255) {
    if (!memcmp(dst, mapped, bytes))
      return 0;
    memcpy(dst, mapped, bytes);
    return 1;
  }
  int changed = 0;
  for (int i = 0; i < pixels; i++, dst += 4, base += 4, mapped += 4)
    for (int c = 0; c < 3; c++) {
      uint8_t value = (base[c] * (255 - opacity) + mapped[c] * opacity + 127) / 255;
      changed |= dst[c] != value;
      dst[c] = value;
    }
  return changed;
}

typedef struct {
  int y, left, right;
} dither_row;

typedef struct {
  img *im;
  const im_palette *palette;
  im_dither method;
  int strength, count;
  uint8_t opacity;
  dither_row rows[IM_DITHER_TILE_EDGE];
} dither_stroke;

static int dither_band(const dither_stroke *stroke) {
  if (!stroke->count)
    return 0;
  enum { edge = IM_DITHER_TILE_EDGE };
  img *im = stroke->im;
  int ty = stroke->rows[0].y / edge * edge;
  int h = im->h - ty < edge ? im->h - ty : edge;
  int tx = im->w, changed = 0;
  uint8_t pixels[edge * edge * 4];
  for (int i = 0; i < stroke->count; i++) {
    int column = stroke->rows[i].left / edge * edge;
    if (column < tx)
      tx = column;
  }
  while (tx < im->w) {
    int end = im->w - tx < edge ? im->w : tx + edge;
    img tile = {end - tx, h, pixels};
    size_t bytes = (size_t)tile.w * 4;
    for (int j = 0; j < h; j++)
      memcpy(pixels + j * bytes, im->p + ((size_t)(ty + j) * im->w + tx) * 4, bytes);
    // Validated options and tile-sized buffers keep mapping allocation-free.
    if (!im_palette_apply_at(&tile, stroke->palette, stroke->method, stroke->strength, tx, ty))
      return -1;
    int next = im->w;
    for (int i = 0; i < stroke->count; i++) {
      dither_row row = stroke->rows[i];
      if (row.right <= tx)
        continue;
      if (row.left >= end) {
        int column = row.left / edge * edge;
        if (column < next)
          next = column;
        continue;
      }
      if (row.right > end)
        next = end;
      int left = row.left > tx ? row.left : tx, right = row.right < end ? row.right : end;
      uint8_t *dst = im->p + ((size_t)row.y * im->w + left) * 4;
      const uint8_t *src = pixels + ((size_t)(row.y - ty) * tile.w + left - tx) * 4;
      changed |= im_dither_span(dst, dst, src, right - left, stroke->opacity);
    }
    tx = next;
  }
  return changed;
}

static int dither_collect(void *ctx, int y, int left, int right) {
  dither_stroke *stroke = ctx;
  int changed = 0;
  // Keep the original image-space spans and map each touched tile once.
  if (stroke->count && y / IM_DITHER_TILE_EDGE != stroke->rows[0].y / IM_DITHER_TILE_EDGE) {
    changed = dither_band(stroke);
    if (changed < 0)
      return -1;
    stroke->count = 0;
  }
  stroke->rows[stroke->count++] = (dither_row){y, left, right};
  return changed;
}

int im_edit_dither(img *im, double x0, double y0, double x1, double y1, int size, uint8_t opacity,
                   const im_palette *palette, im_dither method, int strength) {
  if (!im || !im->p || !img_size_ok(im->w, im->h) || size < IMTOOLS_BRUSH_SIZE_MIN || size > IMTOOLS_BRUSH_SIZE_MAX ||
      !isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1) || !isfinite(hypot(x1 - x0, y1 - y0)) ||
      (palette && (palette->count < 1 || palette->count > 256)) || (unsigned)method >= IM_DITHER_COUNT ||
      strength < 0 || strength > 100)
    return -1;
  if (!opacity)
    return 0;
  im_palette adaptive;
  if (!palette) {
    int x = (int)fmax(0, fmin(im->w - 1, floor(x0)));
    int y = (int)fmax(0, fmin(im->h - 1, floor(y0)));
    if (im_brush_palette(im, &adaptive, 16, IM_QUANT_MEDIAN, x, y))
      return -1;
    palette = &adaptive;
  }
  dither_stroke stroke = {.im = im, .palette = palette, .method = method, .strength = strength, .opacity = opacity};
  int changed = im_edit_brush_spans(im->w, im->h, x0, y0, x1, y1, size, dither_collect, &stroke);
  if (changed < 0)
    return -1;
  int last = dither_band(&stroke);
  return last < 0 ? -1 : changed | last;
}

int im_blur_tile(uint8_t *out, int w, int h, int tx, int ty, int radius, im_blur_method method, im_blur_read read,
                 void *ctx) {
  const int edge = IM_DITHER_TILE_EDGE;
  if (!out || !read || tx < 0 || tx >= w || ty < 0 || ty >= h || radius < 1 || radius > IM_BLUR_TILE_RADIUS_MAX)
    return -1;
  int tw = blur_min(edge, w - tx), th = blur_min(edge, h - ty);
  int left = tx - blur_min(radius, tx), top = ty - blur_min(radius, ty);
  int right = tx + tw + blur_min(radius, w - tx - tw), bottom = ty + th + blur_min(radius, h - ty - th);
  img source;
  if (img_alloc(&source, right - left, bottom - top))
    return -1;
  uint8_t *dst = source.p;
  for (int y = top; y < bottom; y++)
    for (int x = left; x < right; x++, dst += 4)
      memcpy(dst, read(ctx, x, y), 4);
  int result = im_edit_blur_method(&source, 0, 0, source.w, source.h, radius, method);
  if (result >= 0)
    for (int y = 0; y < th; y++)
      memcpy(out + (size_t)y * tw * 4, source.p + ((size_t)(ty - top + y) * source.w + tx - left) * 4, (size_t)tw * 4);
  free(source.p);
  return result < 0 ? -1 : 0;
}

int im_blur_mix(uint8_t *dst, const uint8_t *base, const uint8_t filtered[4], uint8_t opacity) {
  if (!opacity)
    return 0;
  const uint8_t *result = filtered;
  uint8_t mixed[4];
  if (opacity < 255) {
    unsigned back = base[3] * (255 - opacity), front = filtered[3] * opacity;
    unsigned alpha = back + front;
    result = base;
    if (alpha) {
      for (int c = 0; c < 3; c++)
        mixed[c] = (base[c] * back + filtered[c] * front + alpha / 2) / alpha;
      mixed[3] = (alpha + 127) / 255;
      result = mixed;
    }
  }
  if (!memcmp(dst, result, 4))
    return 0;
  memcpy(dst, result, 4);
  return 1;
}

typedef struct {
  int left, right;
  uint8_t *output;
} blur_stroke_row;

typedef struct {
  img *im;
  uint8_t *next;
  int radius;
  im_blur_method method;
  uint8_t opacity;
  int band, left, right;
  blur_stroke_row rows[IM_DITHER_TILE_EDGE];
} blur_stroke;

static const uint8_t *blur_stroke_pixel(void *ctx, int x, int y) {
  const img *im = ctx;
  return im->p + ((size_t)y * im->w + x) * 4;
}

static int count_blur_span(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                           im_brush_mode mode) {
  (void)y;
  (void)coverage;
  (void)rgba;
  (void)mode;
  size_t *pixels = ctx;
  *pixels += right - left;
  return 0;
}

static int render_blur_pixel(const blur_stroke *stroke, uint8_t *dst, int x, int y, uint8_t opacity,
                             const uint8_t *filtered) {
  img *im = stroke->im;
  const uint8_t *base = blur_stroke_pixel(im, x, y);
  memcpy(dst, base, 4);
  if (!opacity)
    return 0;
  uint8_t pixel[4];
  if (!filtered) {
    im_blur_pixel(pixel, im->w, im->h, x, y, stroke->radius, stroke->method, blur_stroke_pixel, im);
    filtered = pixel;
  }
  return im_blur_mix(dst, base, filtered, opacity);
}

static int render_blur_span(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                            im_brush_mode mode) {
  (void)rgba;
  (void)mode;
  blur_stroke *stroke = ctx;
  int changed = 0;
  for (int x = left; x < right; x++, stroke->next += 4) {
    uint8_t opacity = coverage ? (coverage[x - left] * stroke->opacity + 127) / 255 : stroke->opacity;
    changed |= render_blur_pixel(stroke, stroke->next, x, y, opacity, NULL);
  }
  return changed;
}

static int render_blur_band(blur_stroke *stroke) {
  if (!stroke->right)
    return 0;
  enum { edge = IM_DITHER_TILE_EDGE };
  img *im = stroke->im;
  int ty = stroke->band, h = blur_min(edge, im->h - ty), changed = 0;
  uint8_t tile[edge * edge * 4];
  for (int tx = stroke->left / edge * edge; tx < stroke->right; tx += edge) {
    int w = blur_min(edge, im->w - tx), count = 0;
    for (int j = 0; j < h; j++) {
      blur_stroke_row row = stroke->rows[j];
      int left = row.left > tx ? row.left : tx, right = blur_min(row.right, tx + w);
      if (left < right)
        count += right - left;
    }
    // The separable area filters amortize their halo work over the tile.
    int tiled = count >= blur_min(w * h, edge * 8);
    if (tiled && im_blur_tile(tile, im->w, im->h, tx, ty, stroke->radius, stroke->method, blur_stroke_pixel, im))
      return -1;
    for (int j = 0; j < h; j++) {
      blur_stroke_row row = stroke->rows[j];
      int left = row.left > tx ? row.left : tx, right = blur_min(row.right, tx + w);
      for (int x = left; x < right; x++) {
        uint8_t *dst = row.output + (size_t)(x - row.left) * 4;
        const uint8_t *filtered = tiled ? tile + ((size_t)j * w + x - tx) * 4 : NULL;
        changed |= render_blur_pixel(stroke, dst, x, ty + j, dst[0], filtered);
      }
    }
  }
  return changed;
}

static int collect_blur_span(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                             im_brush_mode mode) {
  (void)rgba;
  (void)mode;
  blur_stroke *stroke = ctx;
  enum { edge = IM_DITHER_TILE_EDGE };
  int ty = y / edge * edge, changed = 0;
  blur_stroke_row *row = &stroke->rows[y - ty];
  if (ty != stroke->band || (row->output && row->right != left)) {
    changed = render_blur_band(stroke);
    if (changed < 0)
      return -1;
    stroke->band = ty;
    stroke->left = stroke->im->w;
    stroke->right = 0;
    memset(stroke->rows, 0, sizeof stroke->rows);
  }
  if (!row->output) {
    row->left = left;
    row->output = stroke->next;
  }
  row->right = right;
  if (left < stroke->left)
    stroke->left = left;
  if (right > stroke->right)
    stroke->right = right;
  // Use the output slot to hold opacity until this band is filtered.
  for (int x = left; x < right; x++, stroke->next += 4)
    stroke->next[0] = coverage ? (coverage[x - left] * stroke->opacity + 127) / 255 : stroke->opacity;
  return changed;
}

static int commit_blur_span(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                            im_brush_mode mode) {
  (void)coverage;
  (void)rgba;
  (void)mode;
  blur_stroke *stroke = ctx;
  img *im = stroke->im;
  size_t bytes = (size_t)(right - left) * 4;
  memcpy(im->p + ((size_t)y * im->w + left) * 4, stroke->next, bytes);
  stroke->next += bytes;
  return 0;
}

int im_edit_blur_stroke(img *im, double x0, double y0, double x1, double y1, int size, uint8_t opacity, int radius,
                        im_blur_method method) {
  im_brush brush;
  if (!im || !im->p || !img_size_ok(im->w, im->h) || radius < IMTOOLS_BLUR_RADIUS_MIN ||
      radius > IMTOOLS_BLUR_RADIUS_MAX || (unsigned)method >= IM_BLUR_COUNT ||
      im_brush_begin(&brush, IM_BRUSH_BLUR, size, opacity, 0, x0, y0))
    return -1;
  im_brush run = brush;
  size_t pixels = 0;
  int result = im_brush_move(&run, im, x1, y1, count_blur_span, &pixels);
  if (result < 0 || !pixels)
    return result;
  // Stage only covered pixels so every filter sample reads the unmodified image.
  uint8_t *output = malloc(pixels * 4);
  if (!output)
    return -1;
  blur_stroke stroke = {.im = im, .next = output, .radius = radius, .method = method, .opacity = opacity, .band = -1};
  int tiled = size >= 16 && radius >= 4 && radius <= IM_BLUR_TILE_RADIUS_MAX && method != IM_BLUR_MOTION;
  run = brush;
  result = im_brush_move(&run, im, x1, y1, tiled ? collect_blur_span : render_blur_span, &stroke);
  if (tiled && result >= 0) {
    int last = render_blur_band(&stroke);
    result = last < 0 ? -1 : result | last;
  }
  if (result > 0) {
    stroke.next = output;
    run = brush;
    im_brush_move(&run, im, x1, y1, commit_blur_span, &stroke);
  }
  free(output);
  return result;
}

typedef struct {
  int left, right;
  size_t offset;
} studio_row;

typedef struct {
  studio_row *rows;
  uint8_t *mask;
  uint32_t *paper;
  int top;
} studio_layer;

static int measure_studio(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                          im_brush_mode mode) {
  (void)coverage;
  (void)rgba;
  (void)mode;
  studio_layer *layer = ctx;
  studio_row *row = &layer->rows[y - layer->top];
  if (!row->right || left < row->left)
    row->left = left;
  if (right > row->right)
    row->right = right;
  return 0;
}

static int collect_studio(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                          im_brush_mode mode) {
  studio_layer *layer = ctx;
  const studio_row *row = &layer->rows[y - layer->top];
  size_t start = row->offset + left - row->left;
  for (int col = left; col < right; col++, start++) {
    uint8_t ink = coverage ? coverage[col - left] : 255;
    if (mode == IM_BRUSH_FROM_BASE) {
      if (ink)
        layer->paper[start] = brush_opacity(rgba, ink);
    } else if (ink > layer->mask[start]) {
      layer->mask[start] = ink;
    }
  }
  return 0;
}

static int edit_studio(img *im, im_brush *brush, double x, double y) {
  if (!im || !im->p || im->w <= 0 || im->h <= 0 || !isfinite(hypot(x - brush->x, y - brush->y)))
    return -1;
  if (!(brush->rgba & 255))
    return 0;
  double extent = brush->size * .6 + 2;
  int top = (int)fmin(im->h, fmax(0, floor(fmin(brush->y, y) - extent)));
  int bottom = (int)fmin(im->h, fmax(0, ceil(fmax(brush->y, y) + extent)));
  if (top >= bottom || fmax(brush->x, x) + extent < 0 || fmin(brush->x, x) - extent >= im->w)
    return 0;
  size_t rows = (size_t)(bottom - top);
  if (rows > SIZE_MAX / sizeof(studio_row))
    return -1;
  studio_layer layer = {.rows = calloc(rows, sizeof(studio_row)), .top = top};
  if (!layer.rows)
    return -1;
  im_brush probe = *brush;
  int result = im_brush_move(&probe, im, x, y, measure_studio, &layer);
  int confetti = brush->kind == IM_BRUSH_CONFETTI;
  size_t unit = confetti ? sizeof(uint32_t) : 1, count = 0;
  for (size_t j = 0; result >= 0 && j < rows; j++) {
    studio_row *row = &layer.rows[j];
    size_t width = (size_t)(row->right - row->left);
    if (width > SIZE_MAX / unit - count) {
      result = -1;
      break;
    }
    row->offset = count;
    count += width;
  }
  void *pixels = NULL;
  if (result >= 0 && count) {
    pixels = calloc(count, unit);
    if (!pixels)
      result = -1;
    else {
      layer.mask = confetti ? NULL : pixels;
      layer.paper = confetti ? pixels : NULL;
      result = im_brush_move(brush, im, x, y, collect_studio, &layer);
    }
  }
  for (size_t j = 0; pixels && result >= 0 && j < rows; j++) {
    const studio_row *row = &layer.rows[j];
    uint8_t *out = im->p + (((size_t)top + j) * im->w + row->left) * 4;
    size_t i = row->offset;
    for (int col = row->left; col < row->right; col++, i++, out += 4) {
      if (confetti) {
        if (layer.paper[i] & 255)
          result |= im_edit_brush_pixel(out, out, layer.paper[i]);
      } else if (layer.mask[i]) {
        result |= im_brush_pixel(out, out, brush->rgba, layer.mask[i], IM_BRUSH_FROM_BASE);
      }
    }
  }
  free(pixels);
  free(layer.rows);
  return result;
}

int im_edit_brush(img *im, double x0, double y0, double x1, double y1, im_brush_kind kind, int size, uint32_t rgba,
                  uint32_t seed) {
  if (kind == IM_BRUSH_BLUR)
    return im_edit_blur_stroke(im, x0, y0, x1, y1, size, (uint8_t)rgba, IMTOOLS_BLUR_RADIUS, IM_BLUR_BOX);
  if (kind == IM_BRUSH_DITHER)
    return im_edit_dither(im, x0, y0, x1, y1, size, (uint8_t)rgba, NULL, IM_DITHER_FS, 100);
  im_brush brush;
  if (im_brush_begin(&brush, kind, size, rgba, seed, x0, y0))
    return -1;
  if (kind >= IM_BRUSH_RIBBON)
    return edit_studio(im, &brush, x1, y1);
  return im_brush_move(&brush, im, x1, y1, apply_brush, im);
}
