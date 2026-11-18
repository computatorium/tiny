#ifndef VIEW_GALLERY_H
#define VIEW_GALLERY_H
#include "im.h"

enum { GALLERY_NONE = -1, GALLERY_PREVIOUS = -2, GALLERY_NEXT = -3 };
typedef struct {
  img image;
  uint64_t identity[7];
} ViewOriginal;

void gallery_reveal(int index);
int gallery_layout(int w, int h, double scale, int count);
int gallery_hit(double x, double y);
int gallery_over(double x, double y);
void gallery_scroll(double steps);
void gallery_draw(uint32_t *frame, int w, int h, char **paths, int current, const img *source);
int gallery_pending(void);
int gallery_changed(void);
ViewOriginal gallery_take_original(int index); // Transfers ownership of the cached pixels to the caller.
// Checks whether the file still matches the cached decode.
int gallery_original_valid(const ViewOriginal *original, const char *path);
void gallery_close(void);
#endif
