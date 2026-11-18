#ifndef IM_VIEW_COLOR_JOB_H
#define IM_VIEW_COLOR_JOB_H

#include "color_menu.h"
#include "job.h"
#include <stdatomic.h>

typedef struct {
  img source, result;
  ColorMenuOptions options;
  uint64_t revision;
  atomic_int canceled;
  int dither, release_source, outcome;
} ColorJob;

void color_job_run(void *argument);
void color_job_free(void *argument);
void color_job_wait(const ViewTask *task);

#endif
