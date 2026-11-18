#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "color_job.h"

#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

void color_job_run(void *argument) {
  ColorJob *job = argument;
  im_palette palette;
  job->outcome = -1;
  if (im_palette_canceled(&job->canceled) || color_menu_build(&job->source, &job->options, &palette, &job->canceled) ||
      im_palette_canceled(&job->canceled) || img_alloc(&job->result, job->source.w, job->source.h))
    return;
  size_t bytes = (size_t)job->source.w * job->source.h * 4;
  memcpy(job->result.p, job->source.p, bytes);
  if (!im_palette_canceled(&job->canceled) &&
      !im_palette_apply_interruptible(&job->result, &palette, job->options.method, job->options.strength,
                                      &job->canceled) &&
      !im_palette_canceled(&job->canceled))
    job->outcome = memcmp(job->result.p, job->source.p, bytes) != 0;
}

void color_job_free(void *argument) {
  ColorJob *job = argument;
  if (job->release_source)
    free(job->source.p);
  free(job->result.p);
  free(job);
}

void color_job_wait(const ViewTask *task) {
  while (!view_task_ready(task)) {
#ifdef _WIN32
    Sleep(1);
#else
    nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
#endif
  }
}
