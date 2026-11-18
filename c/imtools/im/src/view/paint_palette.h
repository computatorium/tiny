#ifndef IM_VIEW_PALETTE_H
#define IM_VIEW_PALETTE_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
  const char *name;
  const uint32_t *colors;
  int count;
} ViewPalette;

typedef enum { VIEW_PALETTE_CREATE, VIEW_PALETTE_ADD, VIEW_PALETTE_REMOVE } ViewPaletteEdit;

uint64_t view_palette_revision(void);
int view_palette_count(void);
const ViewPalette *view_palette_at(int index);
const ViewPalette *view_palette_find(const char *name);
int view_palette_default(void);
void view_palette_config(const char *key, const char *value);
int view_palette_is_favorite(uint32_t color);
int view_palette_favorite(uint32_t color, int add, int *index, char *status, size_t cap);
int view_palette_edit_enabled(ViewPaletteEdit edit, int index, uint32_t color);
int view_palette_edit(ViewPaletteEdit edit, int *index, uint32_t color, char *status, size_t cap);
int view_palette_insert(int *palette, int index, uint32_t rgba, char *status, size_t cap);
int view_palette_replace(int *palette, int index, uint32_t rgba, char *status, size_t cap);
int view_palette_delete(int *palette, int index, char *status, size_t cap);
int view_palette_move(int *palette, int from, int to, char *status, size_t cap);
#endif
