#ifndef IM_VIEW_THEME_PORTAL_H
#define IM_VIEW_THEME_PORTAL_H

#include <stdint.h>

// Call from the viewer thread. Available portal values replace the provided fallbacks.
void view_theme_portal_read(int *scheme, int *contrast, uint32_t *accent, int *reduced_motion);
int view_theme_portal_changed(void);

#endif
