#ifndef IM_NAV_DECODE_H
#define IM_NAV_DECODE_H
#include "gallery.h"
#include "job.h"

typedef struct view_paths ViewPaths;
ViewPaths *view_paths_copy(char **paths, int count);
void view_paths_release(ViewPaths *paths);
void view_paths_cancel(ViewPaths *paths);
ViewTask *view_decode_start(ViewPaths *paths, int index, int step, int current, int stdin_failed,
                            ViewOriginal original);
ViewTask *view_decode_stdin(void);
int view_decode_take(ViewTask **task, img *out, int *index);

#endif
