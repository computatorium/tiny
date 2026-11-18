#ifndef VIEW_MENU_H
#define VIEW_MENU_H
#include "view.h"

enum view_menu_page {
  VIEW_MENU_NONE,
  VIEW_MENU_TOOLS,
  VIEW_MENU_FILE,
  VIEW_MENU_EDIT,
  VIEW_MENU_EDIT_TOOLS,
  VIEW_MENU_COLORS,
  VIEW_MENU_VIEW,
  VIEW_MENU_SETTINGS,
  VIEW_MENU_EXPORT_FORMAT,
  VIEW_MENU_BLUR_RADIUS,
  VIEW_MENU_BRUSH_TYPE,
  VIEW_MENU_PALETTES,
  VIEW_MENU_COLOR_COUNT,
  VIEW_MENU_COLOR_QUANTIZER,
  VIEW_MENU_COLOR_DITHER,
  VIEW_MENU_COLOR_STRENGTH,
  VIEW_MENU_APPEARANCE,
  VIEW_MENU_FEEDBACK,
  VIEW_MENU_BLUR,
  VIEW_MENU_COLOR_MAPPING,
  VIEW_MENU_SWATCH,
  VIEW_MENU_ADD_SWATCH,
  VIEW_MENU_BLUR_METHOD,
  VIEW_MENU_PAGE_COUNT
};

struct view_menu_item {
  const char *label, *shortcut;
  int key, tool;
  enum view_menu_page submenu;
};
struct view_menu_group {
  const struct view_menu_item *items;
  size_t count;
};

const struct view_menu_group *view_menu_group(enum view_menu_page page);
const struct view_menu_item *view_menu_find(int key);
int view_menu_enabled(int key);
int view_menu_checked(const struct view_menu_item *item);

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
struct view_popup {
  int open, x, y, w, h, scroll, row, pressed;
  int window_w, window_h, anchor_x, anchor_y;
  int content_width, compact_width, shortcut_width, bitmap_dot;
  char back[40], font[256];
  enum view_menu_page page, root;
};

void view_popup_open(struct view_popup *menu, int w, int h, double x, double y);
void view_popup_open_page(struct view_popup *menu, int w, int h, double x, double y, enum view_menu_page page);
void view_popup_resize(struct view_popup *menu, int w, int h, double x, double y);
int view_popup_at(const struct view_popup *menu, double x, double y);
void view_popup_scroll(struct view_popup *menu, int rows);
int view_popup_key(struct view_popup *menu, int key);
int view_popup_button(struct view_popup *menu, int down, double x, double y);
void view_popup_draw(const struct view_popup *menu, uint32_t *pixels, int w, int h, int scale);

struct view_color_picker {
  int open, digits;
  char hex[9];
};

enum { VIEW_COLOR_PICKER_WIDTH = 266, VIEW_COLOR_PICKER_HEIGHT = 126 };
void view_color_open(struct view_color_picker *picker);
void view_color_dismiss(struct view_color_picker *picker);
void view_color_key(struct view_color_picker *picker, int key);
void view_color_click(struct view_color_picker *picker, int w, int h, int scale, double x, double y);
void view_color_draw(const struct view_color_picker *picker, uint32_t *pixels, int w, int h, int scale);
#endif
#endif
