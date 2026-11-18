#ifndef IM_VIEW_CAPTURE_H
#define IM_VIEW_CAPTURE_H
#include <stddef.h>
int view_capture_start(int command, char *status, size_t size);
int view_capture_pending(void);
int view_capture_changed(char *status, size_t size);
void view_capture_close(void);
#endif
