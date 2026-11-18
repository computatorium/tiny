#include "nav_decode.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct view_paths {
  atomic_uint refs, generation;
  int count;
  char *name[];
};

struct decode {
  ViewPaths *paths;
  ViewOriginal original;
  img image;
  unsigned generation;
  int index, step, current, stdin_failed, found;
};

ViewPaths *view_paths_copy(char **names, int count) {
  if (count < 1 || (size_t)count > (SIZE_MAX - sizeof(ViewPaths)) / sizeof(char *))
    return NULL;
  size_t bytes = sizeof(ViewPaths) + (size_t)count * sizeof(char *);
  for (int i = 0; i < count; i++) {
    size_t len = strlen(names[i]) + 1;
    if (len > SIZE_MAX - bytes)
      return NULL;
    bytes += len;
  }
  ViewPaths *paths = malloc(bytes);
  if (!paths)
    return NULL;
  atomic_init(&paths->refs, 1);
  atomic_init(&paths->generation, 0);
  paths->count = count;
  char *p = (char *)(paths->name + count);
  for (int i = 0; i < count; i++) {
    size_t len = strlen(names[i]) + 1;
    paths->name[i] = memcpy(p, names[i], len);
    p += len;
  }
  return paths;
}

void view_paths_release(ViewPaths *paths) {
  if (paths && atomic_fetch_sub_explicit(&paths->refs, 1, memory_order_acq_rel) == 1)
    free(paths);
}

void view_paths_cancel(ViewPaths *paths) {
  if (paths)
    atomic_fetch_add_explicit(&paths->generation, 1, memory_order_relaxed);
}

static void decode_image(void *argument) {
  struct decode *d = argument;
  ViewPaths *paths = d->paths;
  if (!paths) {
    d->found = im_load_file("-", &d->image, NULL, NULL) >= 0;
    return;
  }
  int first = d->index;
  do {
    if (atomic_load_explicit(&paths->generation, memory_order_relaxed) != d->generation || d->index == d->current)
      return;
    const char *path = paths->name[d->index];
    if (!strcmp(path, "-")) {
      if (!d->stdin_failed) {
        d->found = 1;
        return;
      }
    } else if (d->index == first && d->original.image.p && gallery_original_valid(&d->original, path)) {
      d->image = d->original.image;
      d->original.image = (img){0};
      d->found = 1;
      return;
    } else if (im_load_file(path, &d->image, NULL, NULL) >= 0) {
      d->found = 1;
      return;
    }
    if (!d->step)
      break;
    d->index += d->step;
    if (d->index < 0)
      d->index = paths->count - 1;
    else if (d->index == paths->count)
      d->index = 0;
  } while (d->index != first);
}

static void decode_free(void *argument) {
  struct decode *d = argument;
  view_paths_release(d->paths);
  free(d->original.image.p);
  free(d->image.p);
  free(d);
}

static ViewTask *start(struct decode *d) {
  if (!d)
    return NULL;
  (void)nthreads();
  ViewTask *task = view_task_start(d, decode_image, decode_free);
  if (!task)
    decode_free(d);
  return task;
}

ViewTask *view_decode_start(ViewPaths *paths, int index, int step, int current, int stdin_failed,
                            ViewOriginal original) {
  struct decode *d = paths ? calloc(1, sizeof *d) : NULL;
  if (!d) {
    free(original.image.p);
    return NULL;
  }
  atomic_fetch_add_explicit(&paths->refs, 1, memory_order_relaxed);
  d->paths = paths;
  d->generation = atomic_load_explicit(&paths->generation, memory_order_relaxed);
  d->index = index;
  d->step = step;
  d->current = current;
  d->stdin_failed = stdin_failed;
  d->original = original;
  return start(d);
}

ViewTask *view_decode_stdin(void) { return start(calloc(1, sizeof(struct decode))); }

int view_decode_take(ViewTask **task, img *out, int *index) {
  struct decode *d = view_task_take(task);
  if (!d)
    return 0;
  int found = d->found;
  if (found) {
    *out = d->image;
    *index = d->index;
    d->image = (img){0};
  }
  decode_free(d);
  return found ? 1 : -1;
}
