#ifndef IM_VIEW_FEEDBACK_H
#define IM_VIEW_FEEDBACK_H
#include "view.h"

typedef struct {
  const char *text;
  uint64_t generation;
  int opacity;
} ViewNotice;

int view_feedback_current_mode(void);
void view_feedback_mode(const char *value);
void view_feedback_show(const char *message);
void view_feedback_clear(void);
int view_feedback_pending(void);
int view_feedback_tick(void);
ViewNotice view_feedback_notice(void);
ViewRect view_feedback_draw(uint32_t *fb, int w, int h, double scale, ViewNotice notice);
void view_feedback_close(void);
#endif
