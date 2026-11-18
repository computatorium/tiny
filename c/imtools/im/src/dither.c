#include "palette.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint8_t rgb[3], axis;
} color;

typedef struct {
  int count, gray;
  color colors[256];
} color_map;

typedef struct {
  int best, next;
  float first, second;
} match;

static void sort_axis(color *colors, int count, int axis) {
  for (int i = 1; i < count; i++) {
    color entry = colors[i];
    int j = i;
    for (; j > 0 && colors[j - 1].rgb[axis] > entry.rgb[axis]; j--)
      colors[j] = colors[j - 1];
    colors[j] = entry;
  }
}

// The k-d tree stores each median at the midpoint of its range.
static void build_tree(color *colors, int count) {
  if (count < 2)
    return;

  int axis = 0, spread = -1;
  for (int c = 0; c < 3; c++) {
    int lo = 255, hi = 0;
    for (int i = 0; i < count; i++) {
      int value = colors[i].rgb[c];
      if (value < lo)
        lo = value;
      if (value > hi)
        hi = value;
    }
    if (hi - lo > spread)
      axis = c, spread = hi - lo;
  }

  sort_axis(colors, count, axis);
  int mid = count / 2;
  colors[mid].axis = (uint8_t)axis;
  build_tree(colors, mid);
  build_tree(colors + mid + 1, count - mid - 1);
}

static void prepare_map(color_map *map, const im_palette *palette) {
  map->count = 0;
  map->gray = 1;
  for (int i = 0; i < palette->count; i++) {
    const uint8_t *rgb = palette->rgb[i];
    int j = 0;
    while (j < map->count && memcmp(map->colors[j].rgb, rgb, 3))
      j++;
    if (j < map->count)
      continue;
    color entry = {{rgb[0], rgb[1], rgb[2]}, 0};
    map->colors[map->count++] = entry;
    map->gray &= rgb[0] == rgb[1] && rgb[1] == rgb[2];
  }
  if (map->gray)
    sort_axis(map->colors, map->count, 0);
  else if (map->count > 16)
    build_tree(map->colors, map->count);
}

static void consider(const color *candidate, int index, const float rgb[3], match *result) {
  float r = rgb[0] - candidate->rgb[0], g = rgb[1] - candidate->rgb[1], b = rgb[2] - candidate->rgb[2];
  float distance = r * r + g * g + b * b;
  if (distance < result->first || (distance == result->first && index < result->best)) {
    result->second = result->first;
    result->next = result->best;
    result->first = distance;
    result->best = index;
  } else if (distance < result->second || (distance == result->second && index < result->next)) {
    result->second = distance;
    result->next = index;
  }
}

static void search_tree(const color *colors, int lo, int hi, const float rgb[3], int pair, match *result) {
  int mid = lo + (hi - lo) / 2;
  const color *entry = &colors[mid];
  consider(entry, mid, rgb, result);
  if (hi - lo == 1 || result->first == 0)
    return;

  int axis = entry->axis;
  float offset = rgb[axis] - entry->rgb[axis];
  if (offset < 0) {
    if (lo < mid)
      search_tree(colors, lo, mid, rgb, pair, result);
    if (mid + 1 < hi && offset * offset <= (pair ? result->second : result->first))
      search_tree(colors, mid + 1, hi, rgb, pair, result);
  } else {
    if (mid + 1 < hi)
      search_tree(colors, mid + 1, hi, rgb, pair, result);
    if (lo < mid && offset * offset <= (pair ? result->second : result->first))
      search_tree(colors, lo, mid, rgb, pair, result);
  }
}

static int gray_upper(const color_map *map, float gray) {
  int lo = 0, hi = map->count - 1;
  while (lo < hi) {
    int mid = lo + (hi - lo) / 2;
    if (gray > map->colors[mid].rgb[0])
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

static match find_colors(const color_map *map, const float rgb[3], int pair) {
  match result = {-1, -1, 200000, 200000};
  if (map->gray) {
    int hi = gray_upper(map, rgb[0]);
    consider(&map->colors[hi], hi, rgb, &result);
    if (hi)
      consider(&map->colors[hi - 1], hi - 1, rgb, &result);
  } else if (map->count <= 16) {
    for (int i = 0; i < map->count && result.first != 0; i++)
      consider(&map->colors[i], i, rgb, &result);
  } else {
    search_tree(map->colors, 0, map->count, rgb, pair, &result);
  }
  return result;
}

typedef struct {
  uint32_t key;
  uint8_t best, next;
  uint16_t ratio;
} mapping;

static uint32_t mix_bits(uint32_t value) {
  value ^= value >> 16;
  value *= 0x7feb352du;
  value ^= value >> 15;
  value *= 0x846ca68bu;
  return value ^ (value >> 16);
}

static int bayer_rank(unsigned x, unsigned y, int side) {
  static const uint8_t quad[2][2] = {{0, 2}, {3, 1}};
  int rank = 0;
  for (; side > 1; side >>= 1, x >>= 1, y >>= 1)
    rank = 4 * rank + quad[y & 1][x & 1];
  return rank;
}

static mapping map_color(const color_map *map, const uint8_t *p, uint32_t key, int dither) {
  float rgb[3] = {p[0], p[1], p[2]};
  match result = find_colors(map, rgb, dither);
  mapping entry = {key, (uint8_t)result.best, (uint8_t)result.best, 0};
  if (dither && result.first != 0 && result.next >= 0) {
    const uint8_t *a = map->colors[result.best].rgb, *b = map->colors[result.next].rgb;
    int projection = 0, span = 0;
    for (int c = 0; c < 3; c++) {
      int delta = b[c] - a[c];
      projection += ((int)p[c] - a[c]) * delta;
      span += delta * delta;
    }
    if (projection > 0) {
      entry.next = (uint8_t)result.next;
      int ratio = (int)(((uint64_t)projection * 65536 + span / 2) / span);
      // Keep the same palette order as input colors cross the midpoint.
      if (memcmp(a, b, 3) > 0 && ratio) {
        entry.best = (uint8_t)result.next;
        entry.next = (uint8_t)result.best;
        ratio = 65536 - ratio;
      }
      entry.ratio = (uint16_t)ratio;
    }
  }
  return entry;
}

typedef struct {
  img *im;
  const color_map *map;
  const atomic_int *cancel;
  int side, strength;
  uint32_t x, y;
} map_job;

static void map_rows(void *ctx, int lo, int hi) {
  const map_job *job = ctx;
  img *im = job->im;
  const color_map *map = job->map;
  const atomic_int *cancel = job->cancel;
  mapping cache[1024] = {0};
  uint16_t ordered[8][8];

  if (job->side > 0)
    for (int y = 0; y < job->side; y++)
      for (int x = 0; x < job->side; x++) {
        int rank = bayer_rank((unsigned)x, (unsigned)y, job->side);
        int offset = ((rank * 2 + 1) * 32768 / (job->side * job->side)) - 32768;
        ordered[y][x] = (uint16_t)(32768 + offset * job->strength / 100);
      }

  for (int y = lo; y < hi; y++) {
    uint8_t *p = im->p + (size_t)y * im->w * 4;
    uint32_t global_y = job->y + (uint32_t)y;
    for (int x = 0; x < im->w; x++, p += 4) {
      if (cancel && !(x & 1023) && im_palette_canceled(cancel))
        return;
      if (!p[3])
        continue;
      uint8_t gray[3];
      const uint8_t *rgb = p;
      if (map->gray) {
        gray[0] = gray[1] = gray[2] = im_luma(p);
        rgb = gray;
      }
      uint32_t key = 1 + ((uint32_t)rgb[0] << 16 | (uint32_t)rgb[1] << 8 | rgb[2]);
      mapping *entry = &cache[mix_bits(key) & 1023];
      if (entry->key != key)
        *entry = map_color(map, rgb, key, job->side != 0);

      int index = entry->best;
      if (entry->ratio) {
        uint32_t global_x = job->x + (uint32_t)x;
        int threshold;
        if (job->side > 0) {
          int mask = job->side - 1;
          threshold = ordered[global_y & mask][global_x & mask];
        } else {
          uint32_t hash = mix_bits(global_x ^ mix_bits(global_y + 0x9e3779b9u));
          threshold = 32768 + ((int)(hash >> 16) - 32768) * job->strength / 100;
        }
        if (threshold < entry->ratio)
          index = entry->next;
      }
      memcpy(p, map->colors[index].rgb, 3);
    }
  }
}

typedef struct {
  int dx, dy, weight;
} tap;

typedef struct {
  int count, rows, divisor;
  tap taps[12];
} diffusion;

static const diffusion kernels[IM_DITHER_COUNT] = {
    [IM_DITHER_FS] = {4, 2, 16, {{1, 0, 7}, {-1, 1, 3}, {0, 1, 5}, {1, 1, 1}}},
    [IM_DITHER_ATKINSON] = {6, 3, 8, {{1, 0, 1}, {2, 0, 1}, {-1, 1, 1}, {0, 1, 1}, {1, 1, 1}, {0, 2, 1}}},
    [IM_DITHER_JJN] = {12,
                       3,
                       48,
                       {{1, 0, 7},
                        {2, 0, 5},
                        {-2, 1, 3},
                        {-1, 1, 5},
                        {0, 1, 7},
                        {1, 1, 5},
                        {2, 1, 3},
                        {-2, 2, 1},
                        {-1, 2, 3},
                        {0, 2, 5},
                        {1, 2, 3},
                        {2, 2, 1}}},
    [IM_DITHER_STUCKI] = {12,
                          3,
                          42,
                          {{1, 0, 8},
                           {2, 0, 4},
                           {-2, 1, 2},
                           {-1, 1, 4},
                           {0, 1, 8},
                           {1, 1, 4},
                           {2, 1, 2},
                           {-2, 2, 1},
                           {-1, 2, 2},
                           {0, 2, 4},
                           {1, 2, 2},
                           {2, 2, 1}}},
    [IM_DITHER_BURKES] = {7, 2, 32, {{1, 0, 8}, {2, 0, 4}, {-2, 1, 2}, {-1, 1, 4}, {0, 1, 8}, {1, 1, 4}, {2, 1, 2}}},
    [IM_DITHER_SIERRA] = {10,
                          3,
                          32,
                          {{1, 0, 5},
                           {2, 0, 3},
                           {-2, 1, 2},
                           {-1, 1, 4},
                           {0, 1, 5},
                           {1, 1, 4},
                           {2, 1, 2},
                           {-1, 2, 2},
                           {0, 2, 3},
                           {1, 2, 2}}},
    [IM_DITHER_SIERRA2] = {7, 2, 16, {{1, 0, 4}, {2, 0, 3}, {-2, 1, 1}, {-1, 1, 2}, {0, 1, 3}, {1, 1, 2}, {2, 1, 1}}},
    [IM_DITHER_SIERRA_LITE] = {3, 2, 4, {{1, 0, 2}, {-1, 1, 1}, {0, 1, 1}}},
};

static int diffuse(img *im, const color_map *map, const diffusion *kernel, int strength, const atomic_int *cancel) {
  int channels = map->gray ? 1 : 3;
  int padding = 2 * channels;
  size_t stride = ((size_t)im->w + 4) * channels;
  if (stride > SIZE_MAX / sizeof(float) / (size_t)kernel->rows)
    return -1;
  // A brush tile needs at most three RGB error rows.
  float tile_rows[(IM_DITHER_TILE_EDGE + 4) * 3 * 3];
  size_t count = stride * kernel->rows;
  float *storage = count <= sizeof tile_rows / sizeof *tile_rows ? tile_rows : calloc(count, sizeof *storage);
  if (!storage)
    return -1;
  if (storage == tile_rows)
    memset(storage, 0, count * sizeof *storage);

  float *rows[3];
  for (int i = 0; i < kernel->rows; i++)
    rows[i] = storage + i * stride + padding;

  float weights[12];
  for (int t = 0; t < kernel->count; t++)
    weights[t] = (float)(strength * kernel->taps[t].weight) / (100 * kernel->divisor);

  for (int y = 0; y < im->h; y++) {
    int step = y & 1 ? -1 : 1;
    uint8_t *row = im->p + (size_t)y * im->w * 4;
    for (int i = 0, x = step > 0 ? 0 : im->w - 1; i < im->w; i++, x += step) {
      if (cancel && !(i & 1023) && im_palette_canceled(cancel))
        goto done;
      uint8_t *p = row + (size_t)x * 4;
      if (!p[3])
        continue;
      ptrdiff_t offset = (ptrdiff_t)x * channels;
      float rgb[3];
      int gray = map->gray ? im_luma(p) : 0;
      for (int c = 0; c < channels; c++) {
        float value = (map->gray ? gray : p[c]) + rows[0][offset + c];
        rgb[c] = value < 0 ? 0 : value > 255 ? 255 : value;
      }

      int index;
      if (map->gray) {
        index = gray_upper(map, rgb[0]);
        if (index && 2 * rgb[0] <= map->colors[index - 1].rgb[0] + map->colors[index].rgb[0])
          index--;
      } else {
        index = find_colors(map, rgb, 0).best;
      }
      const uint8_t *nearest = map->colors[index].rgb;
      float error[3];
      for (int c = 0; c < channels; c++)
        error[c] = rgb[c] - nearest[c];
      memcpy(p, nearest, 3);
      for (int t = 0; t < kernel->count; t++) {
        const tap *target = &kernel->taps[t];
        float *dst = rows[target->dy] + offset + target->dx * step * channels;
        for (int c = 0; c < channels; c++)
          dst[c] += error[c] * weights[t];
      }
    }

    // Padding absorbs diffusion taps that extend past either edge.
    float *used = rows[0];
    for (int i = 1; i < kernel->rows; i++)
      rows[i - 1] = rows[i];
    rows[kernel->rows - 1] = used;
    memset(used - padding, 0, stride * sizeof(float));
  }
done:
  if (storage != tile_rows)
    free(storage);
  return im_palette_canceled(cancel) ? -1 : 0;
}

static int palette_apply(img *im, const im_palette *palette, im_dither method, int strength, uint32_t x, uint32_t y,
                         bool parallel, const atomic_int *cancel) {
  if (im_palette_canceled(cancel) || !im || !im->p || !img_size_ok(im->w, im->h) || !palette || palette->count < 1 ||
      palette->count > 256 || (unsigned)method >= IM_DITHER_COUNT || strength < 0 || strength > 100)
    return -1;

  color_map map;
  prepare_map(&map, palette);
  if (strength && map.count > 1 && kernels[method].rows > 0)
    return diffuse(im, &map, &kernels[method], strength, cancel);

  int side = 0;
  if (strength && map.count > 1) {
    static const int sides[IM_DITHER_COUNT] = {
        [IM_DITHER_BAYER2] = 2,
        [IM_DITHER_BAYER4] = 4,
        [IM_DITHER_BAYER8] = 8,
        [IM_DITHER_RANDOM] = -1,
    };
    side = sides[method];
  }
  map_job job = {.im = im, .map = &map, .cancel = cancel, .side = side, .strength = strength, .x = x, .y = y};
  if (parallel && (size_t)im->w * im->h >= 65536)
    par(im->h, map_rows, &job);
  else
    map_rows(&job, 0, im->h);
  return im_palette_canceled(cancel) ? -1 : 0;
}

int im_palette_apply(img *im, const im_palette *palette, im_dither method, int strength) {
  return im_palette_apply_interruptible(im, palette, method, strength, NULL);
}

int im_palette_apply_interruptible(img *im, const im_palette *palette, im_dither method, int strength,
                                   const atomic_int *cancel) {
  return palette_apply(im, palette, method, strength, 0, 0, true, cancel);
}

bool im_palette_apply_at(img *im, const im_palette *palette, im_dither method, int strength, int x, int y) {
  return palette_apply(im, palette, method, strength, (uint32_t)x, (uint32_t)y, false, NULL) == 0;
}
