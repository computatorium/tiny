#include "palette.h"
#include <stdlib.h>
#include <string.h>

enum { QUANT_LEVELS = 32, QUANT_SIDE = QUANT_LEVELS + 1, QUANT_CELLS = QUANT_SIDE * QUANT_SIDE * QUANT_SIDE };
enum { EXACT_SLOT_BITS = 13, EXACT_SLOTS = 1 << EXACT_SLOT_BITS, EXACT_SAMPLES = EXACT_SLOTS / 2 };

typedef struct {
  int64_t count, sum[3];
} quant_moments;

typedef struct {
  int lo[3], hi[3];
  int axis, cut;
  double score;
  quant_moments total;
} quant_box;

typedef struct {
  quant_moments total;
  int rgb[3];
  int key;
} quant_sample;

typedef struct {
  quant_box box;
  int start, end;
} exact_box;

static size_t quant_index(int r, int g, int b) { return (size_t)(r * QUANT_SIDE + g) * QUANT_SIDE + b; }

static int exact_palette(const img *im, im_palette *palette, int colors, const atomic_int *cancel) {
  uint32_t keys[512] = {0};
  for (size_t i = 0, n = (size_t)im->w * im->h; i < n; i++) {
    if (cancel && !(i & 4095) && im_palette_canceled(cancel))
      return -1;
    const uint8_t *p = im->p + i * 4;
    if (!p[3])
      continue;
    uint32_t key = 1 + (((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]);
    unsigned slot = (key * 2654435761u) >> 23;
    while (keys[slot] && keys[slot] != key)
      slot = (slot + 1) & 511;
    if (keys[slot])
      continue;
    if (palette->count == colors)
      return 0;
    keys[slot] = key;
    memcpy(palette->rgb[palette->count++], p, 3);
  }
  if (!palette->count)
    palette->count = 1;
  return 1;
}

static void add_moments(quant_moments *to, const quant_moments *from) {
  to->count += from->count;
  for (int c = 0; c < 3; c++)
    to->sum[c] += from->sum[c];
}

static quant_moments subtract_moments(quant_moments a, quant_moments b) {
  a.count -= b.count;
  for (int c = 0; c < 3; c++)
    a.sum[c] -= b.sum[c];
  return a;
}

// A bounded exact-color table preserves close shades that share a histogram bin.
static int exact_samples(const img *im, quant_sample *samples, const atomic_int *cancel) {
  uint16_t slots[EXACT_SLOTS] = {0};
  int count = 0;
  for (size_t i = 0, n = (size_t)im->w * im->h; i < n; i++) {
    if (cancel && !(i & 4095) && im_palette_canceled(cancel))
      return -1;
    const uint8_t *p = im->p + i * 4;
    if (!p[3])
      continue;
    int key = (p[0] << 16) | (p[1] << 8) | p[2];
    unsigned slot = ((uint32_t)key * 2654435761u) >> (32 - EXACT_SLOT_BITS);
    while (slots[slot] && samples[slots[slot] - 1].key != key)
      slot = (slot + 1) & (EXACT_SLOTS - 1);
    if (!slots[slot]) {
      if (count == EXACT_SAMPLES)
        return 0;
      samples[count] = (quant_sample){.rgb = {p[0] * 16, p[1] * 16, p[2] * 16}, .key = key};
      slots[slot] = ++count;
    }
    samples[slots[slot] - 1].total.count++;
  }
  for (int i = 0; i < count; i++)
    for (int c = 0; c < 3; c++)
      samples[i].total.sum[c] = samples[i].total.count * (samples[i].rgb[c] / 16);
  return count;
}

static int histogram(quant_moments *grid, const img *im, int min_alpha, const atomic_int *cancel) {
  for (size_t i = 0, n = (size_t)im->w * im->h; i < n; i++) {
    if (cancel && !(i & 4095) && im_palette_canceled(cancel))
      return -1;
    const uint8_t *p = im->p + i * 4;
    if (p[3] < min_alpha)
      continue;
    quant_moments *m = grid + quant_index(1 + (p[0] >> 3), 1 + (p[1] >> 3), 1 + (p[2] >> 3));
    m->count++;
    for (int c = 0; c < 3; c++)
      m->sum[c] += p[c];
  }
  return 0;
}

static void prefix_sum(quant_moments *grid) {
  for (int r = 1; r <= QUANT_LEVELS; r++) {
    quant_moments plane[QUANT_SIDE] = {0};
    for (int g = 1; g <= QUANT_LEVELS; g++) {
      quant_moments row = {0};
      for (int b = 1; b <= QUANT_LEVELS; b++) {
        quant_moments *m = grid + quant_index(r, g, b);
        add_moments(&row, m);
        add_moments(&plane[b], &row);
        *m = plane[b];
        add_moments(m, grid + quant_index(r - 1, g, b));
      }
    }
  }
}

// Prefix boundaries are exclusive at lo and inclusive at hi.
static quant_moments volume(const quant_moments *grid, const int lo[3], const int hi[3]) {
  quant_moments high_g =
      subtract_moments(grid[quant_index(hi[0], hi[1], hi[2])], grid[quant_index(lo[0], hi[1], hi[2])]);
  quant_moments low_g =
      subtract_moments(grid[quant_index(hi[0], lo[1], hi[2])], grid[quant_index(lo[0], lo[1], hi[2])]);
  quant_moments high_b = subtract_moments(high_g, low_g);
  high_g = subtract_moments(grid[quant_index(hi[0], hi[1], lo[2])], grid[quant_index(lo[0], hi[1], lo[2])]);
  low_g = subtract_moments(grid[quant_index(hi[0], lo[1], lo[2])], grid[quant_index(lo[0], lo[1], lo[2])]);
  return subtract_moments(high_b, subtract_moments(high_g, low_g));
}

static quant_moments slice(const quant_moments *grid, const quant_box *box, int axis, int cut) {
  int hi[3] = {box->hi[0], box->hi[1], box->hi[2]};
  hi[axis] = cut;
  return volume(grid, box->lo, hi);
}

static void median_cut(const quant_moments *grid, quant_box *box) {
  int longest = 0;
  for (int axis = 0; axis < 3; axis++) {
    int low = box->lo[axis] + 1, high = box->hi[axis];
    while (low < high && !slice(grid, box, axis, low).count)
      low++;
    while (low < high && slice(grid, box, axis, high - 1).count == box->total.count)
      high--;
    box->lo[axis] = low - 1;
    box->hi[axis] = high;
    if (high - low > longest) {
      box->axis = axis;
      longest = high - low;
    }
  }

  box->score = (double)box->total.count * longest;
  if (!longest)
    return;
  int axis = box->axis, low = box->lo[axis] + 1, high = box->hi[axis] - 1;
  while (low < high) {
    int pivot = (low + high) / 2;
    if (slice(grid, box, axis, pivot).count >= (box->total.count + 1) / 2)
      high = pivot;
    else
      low = pivot + 1;
  }
  box->cut = low;
}

static void consider_wu_cut(quant_box *box, int axis, int cut, quant_moments left) {
  quant_moments right = subtract_moments(box->total, left);
  if (!left.count || !right.count)
    return;
  double distance = 0;
  for (int c = 0; c < 3; c++) {
    double delta = (double)left.sum[c] / left.count - (double)right.sum[c] / right.count;
    distance += delta * delta;
  }
  // The gain is the drop in squared error when two centroids replace one.
  double gain = distance * ((double)left.count / box->total.count) * right.count;
  if (gain > box->score) {
    box->score = gain;
    box->axis = axis;
    box->cut = cut;
  }
}

static void wu_cut(const quant_moments *grid, quant_box *box) {
  box->score = 0;
  for (int axis = 0; axis < 3; axis++)
    for (int cut = box->lo[axis] + 1; cut < box->hi[axis]; cut++)
      consider_wu_cut(box, axis, cut, slice(grid, box, axis, cut));
}

static void centroid(uint8_t rgb[3], quant_moments m) {
  for (int c = 0; c < 3; c++)
    rgb[c] = (uint8_t)((m.sum[c] + m.count / 2) / m.count);
}

static void prepare_exact_box(exact_box *entry, const quant_sample *samples, int median) {
  quant_box *box = &entry->box;
  box->score = 0;
  if (entry->end - entry->start == 1) {
    box->total = samples[entry->start].total;
    return;
  }
  box->total = (quant_moments){0};
  quant_moments axis_bins[3][256] = {0};
  for (int i = entry->start; i < entry->end; i++) {
    const quant_sample *sample = samples + i;
    add_moments(&box->total, &sample->total);
    for (int axis = 0; axis < 3; axis++)
      add_moments(&axis_bins[axis][sample->rgb[axis] / 16], &sample->total);
  }
  int longest = 0;
  for (int axis = 0; axis < 3; axis++) {
    const quant_moments *bins = axis_bins[axis];
    int low = 0, high = 255;
    while (!bins[low].count)
      low++;
    while (!bins[high].count)
      high--;
    if (median && high - low <= longest)
      continue;
    quant_moments left = {0};
    for (int cut = low; cut < high; cut++) {
      add_moments(&left, &bins[cut]);
      if (median && (left.count >= (box->total.count + 1) / 2 || cut == high - 1)) {
        longest = high - low;
        box->score = (double)box->total.count * longest;
        box->axis = axis;
        box->cut = cut;
        break;
      }
      if (!median && bins[cut].count)
        consider_wu_cut(box, axis, cut, left);
    }
  }
}

static void partition_exact(quant_sample *samples, int sample_count, im_palette *palette, int colors, int median) {
  exact_box boxes[256] = {{.end = sample_count}};
  prepare_exact_box(boxes, samples, median);
  int count = 1;
  while (count < colors) {
    int best = 0;
    for (int i = 1; i < count; i++)
      if (boxes[i].box.score > boxes[best].box.score)
        best = i;
    exact_box *left = boxes + best;
    if (!left->box.score)
      break;
    int lo = left->start, hi = left->end;
    while (lo < hi) {
      if (samples[lo].rgb[left->box.axis] / 16 <= left->box.cut)
        lo++;
      else {
        quant_sample swap = samples[--hi];
        samples[hi] = samples[lo];
        samples[lo] = swap;
      }
    }
    exact_box *right = boxes + count++;
    right->start = lo;
    right->end = left->end;
    left->end = lo;
    prepare_exact_box(left, samples, median);
    prepare_exact_box(right, samples, median);
  }
  palette->count = count;
  for (int i = 0; i < count; i++)
    centroid(palette->rgb[i], boxes[i].box.total);
}

static void partition_palette(quant_moments *grid, im_palette *palette, int colors, int median, uint8_t *indices) {
  void (*prepare)(const quant_moments *, quant_box *) = median ? median_cut : wu_cut;
  prefix_sum(grid);
  quant_box boxes[256] = {{.hi = {QUANT_LEVELS, QUANT_LEVELS, QUANT_LEVELS}, .total = grid[QUANT_CELLS - 1]}};
  if (!boxes[0].total.count) {
    palette->count = 0;
    return;
  }
  prepare(grid, boxes);
  int count = 1;
  while (count < colors) {
    int best = 0;
    for (int i = 1; i < count; i++)
      if (boxes[i].score > boxes[best].score)
        best = i;
    quant_box left = boxes[best], right = left;
    if (!left.score)
      break;
    left.hi[left.axis] = right.lo[left.axis] = left.cut;
    left.total = volume(grid, left.lo, left.hi);
    right.total = subtract_moments(right.total, left.total);
    prepare(grid, &left);
    prepare(grid, &right);
    boxes[best] = left;
    boxes[count++] = right;
  }
  for (int i = 0; i < count; i++) {
    const quant_box *box = boxes + i;
    centroid(palette->rgb[i], box->total);
    if (indices)
      for (int r = box->lo[0]; r < box->hi[0]; r++)
        for (int g = box->lo[1]; g < box->hi[1]; g++)
          memset(indices + ((r << 10) | (g << 5) | box->lo[2]), i, (size_t)(box->hi[2] - box->lo[2]));
  }
  palette->count = count;
}

static int most_popular_first(const void *a, const void *b) {
  const quant_sample *x = a, *y = b;
  if (x->total.count != y->total.count)
    return x->total.count > y->total.count ? -1 : 1;
  return x->key - y->key;
}

static void populate_palette(quant_sample *samples, int count, im_palette *palette, int colors) {
  qsort(samples, (size_t)count, sizeof *samples, most_popular_first);
  palette->count = count < colors ? count : colors;
  for (int i = 0; i < palette->count; i++)
    centroid(palette->rgb[i], samples[i].total);
}

static void refine_palette(const quant_sample *sample, int count, im_palette *palette, const atomic_int *cancel) {
  for (int iteration = 0; iteration < 8; iteration++) {
    quant_moments clusters[256] = {0};
    int centers[256][3];
    for (int i = 0; i < palette->count; i++)
      for (int c = 0; c < 3; c++)
        centers[i][c] = palette->rgb[i][c] * 16;
    for (int i = 0; i < count; i++) {
      if (cancel && !(i & 255) && im_palette_canceled(cancel))
        return;
      int best = 0, min_distance = 3 * 4080 * 4080 + 1;
      for (int k = 0; k < palette->count; k++) {
        int r = sample[i].rgb[0] - centers[k][0], g = sample[i].rgb[1] - centers[k][1],
            b = sample[i].rgb[2] - centers[k][2];
        int distance = r * r + g * g + b * b;
        if (distance < min_distance) {
          best = k;
          min_distance = distance;
        }
      }
      add_moments(clusters + best, &sample[i].total);
    }
    int changed = 0;
    for (int k = 0; k < palette->count; k++)
      if (clusters[k].count) {
        uint8_t rgb[3];
        centroid(rgb, clusters[k]);
        changed |= memcmp(rgb, palette->rgb[k], 3) != 0;
        memcpy(palette->rgb[k], rgb, 3);
      }
    if (!changed)
      break;
  }
}

int im_palette_build(const img *im, im_palette *palette, int colors, im_quantizer method) {
  return im_palette_build_interruptible(im, palette, colors, method, NULL);
}

int im_brush_palette(const img *im, im_palette *palette, int colors, im_quantizer method, int start_x, int start_y) {
  enum { grid = 32, local = 16 };
  if (!im || !im->p || !img_size_ok(im->w, im->h))
    return -1;
  if ((size_t)im->w * im->h <= grid * grid)
    return im_palette_build(im, palette, colors, method);

  // Sample the whole picture and the starting dab without scanning a large canvas on pointer-down.
  uint8_t pixels[(grid * grid + local * local) * 4];
  int n = 0, cols = im->w < grid ? im->w : grid, rows = im->h < grid ? im->h : grid;
  for (int j = 0; j < rows; j++) {
    int y = (int)((int64_t)(2 * j + 1) * im->h / (2 * rows));
    for (int i = 0; i < cols; i++) {
      int x = (int)((int64_t)(2 * i + 1) * im->w / (2 * cols));
      memcpy(pixels + 4 * n++, im->p + 4 * ((size_t)y * im->w + x), 4);
    }
  }
  int x0 = start_x < local / 2 ? 0 : start_x - local / 2;
  int y0 = start_y < local / 2 ? 0 : start_y - local / 2;
  for (int j = 0; j < local && j < im->h - y0; j++)
    for (int i = 0; i < local && i < im->w - x0; i++)
      memcpy(pixels + 4 * n++, im->p + 4 * ((size_t)(y0 + j) * im->w + x0 + i), 4);
  img sample = {n, 1, pixels};
  return im_palette_build(&sample, palette, colors, method);
}

int im_palette_build_interruptible(const img *im, im_palette *palette, int colors, im_quantizer method,
                                   const atomic_int *cancel) {
  if (!im || !im->p || !palette || !img_size_ok(im->w, im->h) || colors < 1 || colors > 256)
    return -1;
  if (method != IM_QUANT_MEDIAN && method != IM_QUANT_WU && method != IM_QUANT_KMEANS && method != IM_QUANT_POPULARITY)
    return -1;
  im_palette result = {0};
  int exact_result = exact_palette(im, &result, colors, cancel);
  if (exact_result < 0 || im_palette_canceled(cancel))
    return -1;
  if (exact_result) {
    *palette = result;
    return 0;
  }

  quant_sample *exact = malloc(EXACT_SAMPLES * sizeof *exact);
  if (!exact)
    return -1;
  int exact_count = exact_samples(im, exact, cancel);
  if (exact_count < 0) {
    free(exact);
    return -1;
  }
  if (exact_count) {
    if (method == IM_QUANT_POPULARITY)
      populate_palette(exact, exact_count, &result, colors);
    else {
      partition_exact(exact, exact_count, &result, colors, method == IM_QUANT_MEDIAN);
      if (method == IM_QUANT_KMEANS)
        refine_palette(exact, exact_count, &result, cancel);
    }
    free(exact);
    if (im_palette_canceled(cancel))
      return -1;
    *palette = result;
    return 0;
  }
  free(exact);

  quant_moments *grid = calloc(QUANT_CELLS, sizeof *grid);
  if (!grid)
    return -1;
  if (histogram(grid, im, 1, cancel)) {
    free(grid);
    return -1;
  }
  if (method == IM_QUANT_MEDIAN || method == IM_QUANT_WU)
    partition_palette(grid, &result, colors, method == IM_QUANT_MEDIAN, NULL);
  else {
    quant_sample *samples = malloc(IM_PALETTE_BINS * sizeof *samples);
    if (!samples) {
      free(grid);
      return -1;
    }
    int count = 0;
    for (int key = 0; key < QUANT_CELLS; key++) {
      quant_moments m = grid[key];
      if (!m.count)
        continue;
      quant_sample *sample = samples + count++;
      sample->key = key;
      sample->total = m;
      for (int c = 0; c < 3; c++)
        sample->rgb[c] = (int)((m.sum[c] * 16 + m.count / 2) / m.count);
    }
    if (method == IM_QUANT_POPULARITY)
      populate_palette(samples, count, &result, colors);
    else {
      partition_palette(grid, &result, colors, 0, NULL);
      refine_palette(samples, count, &result, cancel);
    }
    free(samples);
  }
  free(grid);
  if (im_palette_canceled(cancel))
    return -1;
  *palette = result;
  return 0;
}

int im_palette_indexed(const img *im, im_palette *palette, int colors, int min_alpha,
                       uint8_t indices[IM_PALETTE_BINS]) {
  if (!im || !im->p || !palette || !indices || !img_size_ok(im->w, im->h) || colors < 1 || colors > 256 ||
      min_alpha < 0 || min_alpha > 255)
    return -1;
  quant_moments *grid = calloc(QUANT_CELLS, sizeof *grid);
  if (!grid)
    return -1;
  histogram(grid, im, min_alpha, NULL);
  partition_palette(grid, palette, colors, 1, indices);
  free(grid);
  return 0;
}
