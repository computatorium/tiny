#ifndef IM_VIEW_BRUSH_PREVIEW_H
#define IM_VIEW_BRUSH_PREVIEW_H
#include <stdint.h>
void view_brush_preview(uint32_t *pixels, int stride, int x, int y, int w, int h, int kind, int size, uint32_t rgba,
                        uint32_t background, double scale);
void view_brush_tip(uint32_t *pixels, int stride, int x, int y, int w, int h, int kind, int size, uint32_t rgba,
                    uint32_t background, double scale);
void view_brush_previews_close(void);
#endif
