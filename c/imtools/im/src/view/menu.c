#include "menu.h"
#include "capture.h"
#include "theme.h"
#include "color_menu.h"
#include "../edit.h"
#include <stdio.h>
#include <string.h>

static const struct view_menu_item tools[] = {
    {.label = "File", .submenu = VIEW_MENU_FILE},        {.label = "Edit", .submenu = VIEW_MENU_EDIT},
    {.label = "Tools", .submenu = VIEW_MENU_EDIT_TOOLS}, {.label = "Colors", .submenu = VIEW_MENU_COLORS},
    {.label = "View", .submenu = VIEW_MENU_VIEW},        {.label = "Settings", .submenu = VIEW_MENU_SETTINGS},
};
static const struct view_menu_item file[] = {
    {"Capture Region or Window...", "", K_CAPTURE_REGION, -1, VIEW_MENU_NONE},
    {"Capture All Screens", "", K_CAPTURE_ALL, -1, VIEW_MENU_NONE},
    {.label = "Export Format", .submenu = VIEW_MENU_EXPORT_FORMAT},
};
static const struct view_menu_item edit[] = {
    {"Undo", "Ctrl+Z", K_UNDO, -1, VIEW_MENU_NONE},       {"Redo", "Ctrl+Y", K_REDO, -1, VIEW_MENU_NONE},
    {"Copy Image", "Ctrl+C", K_COPY, -1, VIEW_MENU_NONE}, {"Rotate Right", "R", 'r', -1, VIEW_MENU_NONE},
    {"Rotate Left", "L", 'l', -1, VIEW_MENU_NONE},        {"Flip Horizontal", "H", 'h', -1, VIEW_MENU_NONE},
    {"Flip Vertical", "V", 'v', -1, VIEW_MENU_NONE},
};
#define BLUR_RADIUS(n) {#n " px", "", K_BLUR_RADIUS_BASE + n, -1, VIEW_MENU_NONE}
static const struct view_menu_item blur_radii[] = {
    {"Decrease Radius", "", K_BLUR_SMALLER, -1, VIEW_MENU_NONE},
    {"Increase Radius", "", K_BLUR_LARGER, -1, VIEW_MENU_NONE},
    BLUR_RADIUS(1),
    BLUR_RADIUS(4),
    BLUR_RADIUS(8),
    BLUR_RADIUS(12),
    BLUR_RADIUS(16),
    BLUR_RADIUS(24),
    BLUR_RADIUS(32),
    BLUR_RADIUS(64),
    BLUR_RADIUS(128),
};
#undef BLUR_RADIUS
static const struct view_menu_item edit_tools[] = {
    {"Pan", "M", 'm', VIEW_TOOL_PAN, VIEW_MENU_NONE},
    {.label = "Brushes", .submenu = VIEW_MENU_BRUSH_TYPE},
    {"Crop", "C", 'c', VIEW_TOOL_CROP, VIEW_MENU_NONE},
    {"Blur Area", "A", 'a', VIEW_TOOL_BLUR, VIEW_MENU_NONE},
    {"Redact Area", "X", 'x', VIEW_TOOL_REDACT, VIEW_MENU_NONE},
    {"Apply Selection", "Enter", '\r', -1, VIEW_MENU_NONE},
};
static const struct view_menu_item display[] = {
    {"Fit to Window", "0", '0', -1, VIEW_MENU_NONE},
    {"Actual Pixels", "1", '1', -1, VIEW_MENU_NONE},
    {"Zoom In", "+", '+', -1, VIEW_MENU_NONE},
    {"Zoom Out", "-", '-', -1, VIEW_MENU_NONE},
    {"Full Screen", "B", 'b', -1, VIEW_MENU_NONE},
    {"Thumbnails", "T", 't', -1, VIEW_MENU_NONE},
    {"Previous Image", "P", 'p', -1, VIEW_MENU_NONE},
    {"Next Image", "N", 'n', -1, VIEW_MENU_NONE},
    {"First Image", "Home", K_HOME, -1, VIEW_MENU_NONE},
    {"Last Image", "End", K_END, -1, VIEW_MENU_NONE},
    {"Show Image Bounds", "", K_SHOW_BOUNDS, -1, VIEW_MENU_NONE},
    {"Help", "?", '?', -1, VIEW_MENU_NONE},
};
static const struct view_menu_item settings[] = {
    {.label = "Appearance", .submenu = VIEW_MENU_APPEARANCE},
    {.label = "Feedback", .submenu = VIEW_MENU_FEEDBACK},
    {.label = "Blur", .submenu = VIEW_MENU_BLUR},
    {.label = "Color Mapping", .submenu = VIEW_MENU_COLOR_MAPPING},
    {"Floating Paint Controls", "", K_PAINT_DOCK, -1, VIEW_MENU_NONE},
};
static const struct view_menu_item appearance[] = {
    {"System", "", K_APPEARANCE_SYSTEM, -1, VIEW_MENU_NONE},
    {"Light", "", K_APPEARANCE_LIGHT, -1, VIEW_MENU_NONE},
    {"Dark", "", K_APPEARANCE_DARK, -1, VIEW_MENU_NONE},
};
static const struct view_menu_item feedback[] = {
    {"Automatic", "", K_FEEDBACK_AUTO, -1, VIEW_MENU_NONE},
    {"Static", "", K_FEEDBACK_STATIC, -1, VIEW_MENU_NONE},
    {"Off", "", K_FEEDBACK_OFF, -1, VIEW_MENU_NONE},
};
static const struct view_menu_item blur[] = {
    {.label = "Method", .submenu = VIEW_MENU_BLUR_METHOD},
    {.label = "Radius", .submenu = VIEW_MENU_BLUR_RADIUS},
};
static const struct view_menu_item blur_methods[] = {
    {"Box", "", K_BLUR_METHOD_BASE + IM_BLUR_BOX, -1, VIEW_MENU_NONE},
    {"Gaussian", "", K_BLUR_METHOD_BASE + IM_BLUR_GAUSSIAN, -1, VIEW_MENU_NONE},
    {"Motion", "", K_BLUR_METHOD_BASE + IM_BLUR_MOTION, -1, VIEW_MENU_NONE},
    {"Surface", "", K_BLUR_METHOD_BASE + IM_BLUR_SURFACE, -1, VIEW_MENU_NONE},
};
static const struct view_menu_item add_swatch[] = {
    {"Choose Color...", "", K_PALETTE_PICK_ADD, -1, VIEW_MENU_NONE},
    {"Pick from Image", "", K_PALETTE_SAMPLE_ADD, -1, VIEW_MENU_NONE},
};
static const struct view_menu_item swatch[] = {
    {"Edit Color...", "", K_PALETTE_EDIT, -1, VIEW_MENU_NONE},
    {"Pick from Image", "", K_PALETTE_SAMPLE_EDIT, -1, VIEW_MENU_NONE},
    {"Delete Swatch", "", K_PALETTE_DELETE, -1, VIEW_MENU_NONE},
};
static const struct view_menu_item palettes[] = {
    {"Create Palette", "", K_PALETTE_CREATE, -1, VIEW_MENU_NONE},
    {"Add Color to Palette", "", K_PALETTE_ADD, -1, VIEW_MENU_NONE},
    {"Remove Color from Palette", "", K_PALETTE_REMOVE, -1, VIEW_MENU_NONE},
    {"Add Color to Favorites", "", K_FAVORITE_ADD, -1, VIEW_MENU_NONE},
    {"Remove Color from Favorites", "", K_FAVORITE_REMOVE, -1, VIEW_MENU_NONE},
};
#define BRUSH_ITEM(name, type) {name, "", K_BRUSH_TYPE_BASE + IM_BRUSH_##type, -1, VIEW_MENU_NONE}
static const struct view_menu_item brush_types[] = {
    BRUSH_ITEM("Velocity", VELOCITY), BRUSH_ITEM("Round", ROUND),       BRUSH_ITEM("Soft", SOFT),
    BRUSH_ITEM("Chisel", CHISEL),     BRUSH_ITEM("Spray", SPRAY),       BRUSH_ITEM("Fluid", FLUID),
    BRUSH_ITEM("Pencil", PENCIL),     BRUSH_ITEM("Marker", MARKER),     BRUSH_ITEM("Dither", DITHER),
    BRUSH_ITEM("Eraser", ERASER),     BRUSH_ITEM("Blur", BLUR),         BRUSH_ITEM("Ribbon", RIBBON),
    BRUSH_ITEM("Charcoal", CHARCOAL), BRUSH_ITEM("Confetti", CONFETTI),
};
#undef BRUSH_ITEM
#define COLOR_ITEM(name, key) {name, "", key, -1, VIEW_MENU_NONE}
static const struct view_menu_item colors[] = {
    {"Brush Color...", "G", K_BRUSH_COLOR, -1, VIEW_MENU_NONE},
    {"Pick Color from Screen...", "", K_CAPTURE_COLOR, -1, VIEW_MENU_NONE},
    {.label = "Paint Palette", .submenu = VIEW_MENU_PALETTES},
    COLOR_ITEM("Quantize Image", K_QUANTIZE),
    COLOR_ITEM("Dither Image", K_DITHER),
};
static const struct view_menu_item color_mapping[] = {
    COLOR_ITEM("Adaptive Palette", K_COLOR_ADAPTIVE),
    COLOR_ITEM("Active Paint Palette", K_COLOR_PAINT),
    {.label = "Adaptive Colors", .submenu = VIEW_MENU_COLOR_COUNT},
    {.label = "Adaptive Quantizer", .submenu = VIEW_MENU_COLOR_QUANTIZER},
    {.label = "Dither Method", .submenu = VIEW_MENU_COLOR_DITHER},
    {.label = "Dither Strength", .submenu = VIEW_MENU_COLOR_STRENGTH},
};
#define COLOR_COUNT(n) COLOR_ITEM(#n, K_COLOR_COUNT_BASE + n)
static const struct view_menu_item color_counts[] = {
    COLOR_COUNT(2),  COLOR_COUNT(4),  COLOR_COUNT(8),  COLOR_COUNT(16),  COLOR_COUNT(24),  COLOR_COUNT(32),
    COLOR_COUNT(48), COLOR_COUNT(64), COLOR_COUNT(96), COLOR_COUNT(128), COLOR_COUNT(192), COLOR_COUNT(256),
};
#undef COLOR_COUNT
static const struct view_menu_item quantizers[] = {
    COLOR_ITEM("Median Cut", K_COLOR_QUANTIZER_BASE + IM_QUANT_MEDIAN),
    COLOR_ITEM("Wu", K_COLOR_QUANTIZER_BASE + IM_QUANT_WU),
    COLOR_ITEM("K-Means", K_COLOR_QUANTIZER_BASE + IM_QUANT_KMEANS),
    COLOR_ITEM("Popularity", K_COLOR_QUANTIZER_BASE + IM_QUANT_POPULARITY),
};
static const struct view_menu_item dither_methods[] = {
    COLOR_ITEM("None", K_COLOR_DITHER_BASE + IM_DITHER_NONE),
    COLOR_ITEM("Bayer 2x2", K_COLOR_DITHER_BASE + IM_DITHER_BAYER2),
    COLOR_ITEM("Bayer 4x4", K_COLOR_DITHER_BASE + IM_DITHER_BAYER4),
    COLOR_ITEM("Bayer 8x8", K_COLOR_DITHER_BASE + IM_DITHER_BAYER8),
    COLOR_ITEM("Random", K_COLOR_DITHER_BASE + IM_DITHER_RANDOM),
    COLOR_ITEM("Floyd-Steinberg", K_COLOR_DITHER_BASE + IM_DITHER_FS),
    COLOR_ITEM("Atkinson", K_COLOR_DITHER_BASE + IM_DITHER_ATKINSON),
    COLOR_ITEM("Jarvis-Judice-Ninke", K_COLOR_DITHER_BASE + IM_DITHER_JJN),
    COLOR_ITEM("Stucki", K_COLOR_DITHER_BASE + IM_DITHER_STUCKI),
    COLOR_ITEM("Burkes", K_COLOR_DITHER_BASE + IM_DITHER_BURKES),
    COLOR_ITEM("Sierra", K_COLOR_DITHER_BASE + IM_DITHER_SIERRA),
    COLOR_ITEM("Two-Row Sierra", K_COLOR_DITHER_BASE + IM_DITHER_SIERRA2),
    COLOR_ITEM("Sierra Lite", K_COLOR_DITHER_BASE + IM_DITHER_SIERRA_LITE),
};
#define DITHER_STRENGTH(n) COLOR_ITEM(#n "%", K_COLOR_STRENGTH_BASE + n)
static const struct view_menu_item dither_strengths[] = {
    DITHER_STRENGTH(0),  DITHER_STRENGTH(10), DITHER_STRENGTH(25),  DITHER_STRENGTH(50),
    DITHER_STRENGTH(75), DITHER_STRENGTH(90), DITHER_STRENGTH(100),
};
#undef DITHER_STRENGTH
#undef COLOR_ITEM
#define ROW_COUNT(items) (sizeof items / sizeof *items)
#define MENU_GROUP(items) {items, ROW_COUNT(items)}
static const struct view_menu_group groups[VIEW_MENU_PAGE_COUNT] = {
    [VIEW_MENU_TOOLS] = MENU_GROUP(tools),
    [VIEW_MENU_FILE] = MENU_GROUP(file),
    [VIEW_MENU_EDIT] = MENU_GROUP(edit),
    [VIEW_MENU_EDIT_TOOLS] = MENU_GROUP(edit_tools),
    [VIEW_MENU_APPEARANCE] = MENU_GROUP(appearance),
    [VIEW_MENU_FEEDBACK] = MENU_GROUP(feedback),
    [VIEW_MENU_BLUR] = MENU_GROUP(blur),
    [VIEW_MENU_BLUR_METHOD] = MENU_GROUP(blur_methods),
    [VIEW_MENU_COLOR_MAPPING] = MENU_GROUP(color_mapping),
    [VIEW_MENU_ADD_SWATCH] = MENU_GROUP(add_swatch),
    [VIEW_MENU_SWATCH] = MENU_GROUP(swatch),
    [VIEW_MENU_COLORS] = MENU_GROUP(colors),
    [VIEW_MENU_VIEW] = MENU_GROUP(display),
    [VIEW_MENU_SETTINGS] = MENU_GROUP(settings),
    [VIEW_MENU_BLUR_RADIUS] = MENU_GROUP(blur_radii),
    [VIEW_MENU_BRUSH_TYPE] = MENU_GROUP(brush_types),
    [VIEW_MENU_PALETTES] = MENU_GROUP(palettes),
    [VIEW_MENU_COLOR_COUNT] = MENU_GROUP(color_counts),
    [VIEW_MENU_COLOR_QUANTIZER] = MENU_GROUP(quantizers),
    [VIEW_MENU_COLOR_DITHER] = MENU_GROUP(dither_methods),
    [VIEW_MENU_COLOR_STRENGTH] = MENU_GROUP(dither_strengths),
};
#undef MENU_GROUP

enum { NUMERIC_MENU_ROWS = ROW_COUNT(color_counts) + 2, NUMERIC_LABEL_CAP = 16 };
_Static_assert(ROW_COUNT(blur_radii) + 2 <= NUMERIC_MENU_ROWS, "blur radius menu capacity");
_Static_assert(ROW_COUNT(dither_strengths) + 1 <= NUMERIC_MENU_ROWS, "dither strength menu capacity");
#undef ROW_COUNT

struct numeric_menu {
  struct view_menu_item items[NUMERIC_MENU_ROWS];
  struct view_menu_group group;
  char default_label[NUMERIC_LABEL_CAP], current_label[NUMERIC_LABEL_CAP];
  int number;
};

static void numeric_menu_append(struct numeric_menu *menu, int base, int number, const char *format, char *label) {
  if (number < 0)
    return;
  int key = base + number;
  for (size_t i = 0; i < menu->group.count; i++)
    if (menu->items[i].key == key)
      return;
  snprintf(label, NUMERIC_LABEL_CAP, format, number);
  menu->items[menu->group.count++] = (struct view_menu_item){label, "", key, -1, VIEW_MENU_NONE};
}

static const struct view_menu_group *numeric_menu_group(struct numeric_menu *menu, enum view_menu_page page, int base,
                                                        int number, int default_number, const char *format) {
  if (menu->group.items && menu->number == number)
    return &menu->group;
  const struct view_menu_group *presets = &groups[page];
  memcpy(menu->items, presets->items, presets->count * sizeof *menu->items);
  menu->group = (struct view_menu_group){menu->items, presets->count};
  numeric_menu_append(menu, base, default_number, format, menu->default_label);
  numeric_menu_append(menu, base, number, format, menu->current_label);
  menu->number = number;
  return &menu->group;
}

const struct view_menu_group *view_menu_group(enum view_menu_page page) {
  static struct numeric_menu radius, count, strength;
  if (page == VIEW_MENU_BLUR_RADIUS)
    return numeric_menu_group(&radius, page, K_BLUR_RADIUS_BASE, view_blur_radius(), IMTOOLS_BLUR_RADIUS, "%d px");
  if (page == VIEW_MENU_COLOR_COUNT)
    return numeric_menu_group(&count, page, K_COLOR_COUNT_BASE, color_menu_count(), -1, "%d");
  if (page == VIEW_MENU_COLOR_STRENGTH)
    return numeric_menu_group(&strength, page, K_COLOR_STRENGTH_BASE, color_menu_strength(), -1, "%d%%");
  if (page != VIEW_MENU_EXPORT_FORMAT)
    return &groups[page];
  static struct view_menu_item items[NFMT];
  static struct view_menu_group exports;
  if (!exports.items) {
    exports.items = items;
    for (int fmt = 0; fmt < NFMT; fmt++)
      if (im_can_write(fmt))
        items[exports.count++] =
            (struct view_menu_item){view_format_label(fmt), fmt == PNG ? "Ctrl+S" : "",
                                    fmt == PNG ? 's' : K_EXPORT_FORMAT_BASE + fmt, -1, VIEW_MENU_NONE};
  }
  return &exports;
}

const struct view_menu_item *view_menu_find(int key) {
  if (!key)
    return NULL;
  for (int p = VIEW_MENU_TOOLS; p < VIEW_MENU_PAGE_COUNT; p++) {
    const struct view_menu_group *group = view_menu_group(p);
    for (size_t i = 0; i < group->count; i++)
      if (group->items[i].key == key)
        return &group->items[i];
  }
  return NULL;
}

int view_menu_enabled(int key) {
  if (key == K_PAINT_DOCK)
    return view_tool() == VIEW_TOOL_BRUSH;
  if (key == K_BLUR_SMALLER)
    return view_blur_radius() > IMTOOLS_BLUR_RADIUS_MIN;
  if (key == K_BLUR_LARGER)
    return view_blur_radius() < IMTOOLS_BLUR_RADIUS_MAX;
  if (key == K_BRUSH_SMALLER)
    return view_brush_size() > IMTOOLS_BRUSH_SIZE_MIN;
  if (key == K_BRUSH_LARGER)
    return view_brush_size() < IMTOOLS_BRUSH_SIZE_MAX;
  if (key >= K_CAPTURE_REGION && key <= K_CAPTURE_COLOR)
    return !view_capture_pending();
  if (key == 't' || key == 'p' || key == 'n' || key == K_HOME || key == K_END)
    return view_can_browse();
  if (key == K_UNDO)
    return view_can_undo();
  if (key == K_REDO)
    return view_can_redo();
  if (key == K_FAVORITE_ADD || key == K_FAVORITE_REMOVE)
    return !!view_palette_is_favorite(view_brush_color()) == (key == K_FAVORITE_REMOVE);
  if (key >= K_PALETTE_CREATE && key <= K_PALETTE_REMOVE)
    return view_palette_key_enabled(key);
  if (key == '\r') {
    int x, y, w, h;
    return view_selection(&x, &y, &w, &h);
  }
  return key != 0;
}

int view_menu_checked(const struct view_menu_item *item) {
  if (item->key >= K_FEEDBACK_AUTO && item->key <= K_SHOW_BOUNDS)
    return view_feedback_checked(item->key);
  if (item->key == K_PAINT_DOCK)
    return view_paint_detached();
  if (item->key >= K_APPEARANCE_SYSTEM && item->key <= K_APPEARANCE_DARK)
    return item->key - K_APPEARANCE_SYSTEM == (int)view_theme_mode();
  if (item->submenu)
    return 0;
  if (item->tool >= 0)
    return item->tool == view_tool();
  if (item->key >= K_BRUSH_TYPE_BASE && item->key < K_BRUSH_TYPE_BASE + IM_BRUSH_COUNT)
    return item->key - K_BRUSH_TYPE_BASE == view_brush_type();
  if (item->key >= K_BLUR_METHOD_BASE && item->key < K_BLUR_METHOD_BASE + IM_BLUR_COUNT)
    return item->key - K_BLUR_METHOD_BASE == view_blur_method();
  if (item->key >= K_BLUR_RADIUS_BASE + IMTOOLS_BLUR_RADIUS_MIN &&
      item->key <= K_BLUR_RADIUS_BASE + IMTOOLS_BLUR_RADIUS_MAX)
    return item->key - K_BLUR_RADIUS_BASE == view_blur_radius();
  return color_menu_checked(item->key) || (item->key == 't' && view_thumbnails());
}

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
#include "../../../common/glyph.h"
#include "brush_preview.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef HAVE_PANGOCAIRO
#include <pango/pangocairo.h>
#endif

enum {
  ROW_HEIGHT = 21,
  PAD = 4,
  NO_ROW = -1,
  LABEL_START = 20,
  RIGHT_INSET = 12,
  COLUMN_GAP = 8,
  CHEVRON_WIDTH = 6,
  MENU_FONT_PX = 14,
  PREVIEW_WIDTH = 52,
};

static void popup_measure(struct view_popup *menu);

static int popup_has_back(const struct view_popup *menu) { return menu->page != menu->root; }
static int popup_count(const struct view_popup *menu) {
  return (int)view_menu_group(menu->page)->count + popup_has_back(menu);
}
static int popup_visible(const struct view_popup *menu) {
  int rows = (menu->h - 2 * PAD) / ROW_HEIGHT;
  return rows > 0 ? rows : 1;
}
static const struct view_menu_item *popup_item(const struct view_popup *menu, int row) {
  int index = row - popup_has_back(menu);
  const struct view_menu_group *group = view_menu_group(menu->page);
  return index >= 0 && (size_t)index < group->count ? &group->items[index] : NULL;
}
static int popup_enabled(const struct view_popup *menu, int row) {
  if (row == 0 && popup_has_back(menu))
    return 1;
  const struct view_menu_item *item = popup_item(menu, row);
  return item && (item->submenu || view_menu_enabled(item->key));
}
static void popup_layout(struct view_popup *menu) {
  int height = popup_count(menu) * ROW_HEIGHT + 2 * PAD;
  int width = menu->content_width;
  menu->bitmap_dot = 2;
  if (menu->compact_width && width > menu->window_w) {
    width = menu->compact_width;
    menu->bitmap_dot = 1;
  }
  menu->w = menu->window_w < width ? menu->window_w : width;
  menu->h = menu->window_h < height ? menu->window_h : height;
  menu->x = menu->anchor_x > menu->window_w - menu->w ? menu->window_w - menu->w : menu->anchor_x;
  menu->y = menu->anchor_y > menu->window_h - menu->h ? menu->window_h - menu->h : menu->anchor_y;
}
static void popup_select(struct view_popup *menu, int row);

void view_popup_open_page(struct view_popup *menu, int w, int h, double x, double y, enum view_menu_page page) {
  *menu = (struct view_popup){.open = 1,
                              .row = NO_ROW,
                              .pressed = NO_ROW,
                              .root = page,
                              .page = page,
                              .window_w = w,
                              .window_h = h,
                              .anchor_x = x < 0   ? 0
                                          : x > w ? w
                                                  : (int)x,
                              .anchor_y = y < 0   ? 0
                                          : y > h ? h
                                                  : (int)y};
  popup_measure(menu);
  popup_layout(menu);
  if (page == VIEW_MENU_BRUSH_TYPE) {
    const struct view_menu_group *group = view_menu_group(page);
    for (size_t i = 0; i < group->count; i++)
      if (view_menu_checked(&group->items[i])) {
        popup_select(menu, (int)i);
        break;
      }
  }
}

void view_popup_open(struct view_popup *menu, int w, int h, double x, double y) {
  view_popup_open_page(menu, w, h, x, y, VIEW_MENU_TOOLS);
}

int view_popup_at(const struct view_popup *menu, double x, double y) {
  x -= menu->x;
  y -= menu->y;
  if (x < 0 || x >= menu->w || y < PAD || y >= menu->h)
    return NO_ROW;
  int offset = ((int)y - PAD) / ROW_HEIGHT, row = menu->scroll + offset;
  return offset < popup_visible(menu) && popup_enabled(menu, row) ? row : NO_ROW;
}

void view_popup_scroll(struct view_popup *menu, int rows) {
  int scroll = menu->scroll + rows, max = popup_count(menu) - popup_visible(menu);
  menu->scroll = scroll <= 0 || max <= 0 ? 0 : scroll > max ? max : scroll;
  menu->row = menu->pressed = NO_ROW;
}

static void popup_select(struct view_popup *menu, int row) {
  menu->row = row;
  if (row < menu->scroll)
    menu->scroll = row;
  else if (row >= menu->scroll + popup_visible(menu))
    menu->scroll = row - popup_visible(menu) + 1;
}
void view_popup_resize(struct view_popup *menu, int w, int h, double x, double y) {
  int selected = menu->row;
  menu->window_w = w;
  menu->window_h = h;
  menu->anchor_x = x < 0 ? 0 : x > w ? w : (int)x;
  menu->anchor_y = y < 0 ? 0 : y > h ? h : (int)y;
  popup_layout(menu);
  view_popup_scroll(menu, 0);
  if (selected != NO_ROW)
    popup_select(menu, selected);
}
static void popup_step(struct view_popup *menu, int direction) {
  int count = popup_count(menu);
  int row = menu->row;
  if (row == NO_ROW)
    row = direction > 0 ? count - 1 : 0;
  for (int i = 0; i < count; i++) {
    row = (row + direction + count) % count;
    if (popup_enabled(menu, row)) {
      popup_select(menu, row);
      return;
    }
  }
}
static void popup_page(struct view_popup *menu, enum view_menu_page page) {
  menu->page = page;
  menu->scroll = 0;
  menu->row = menu->pressed = NO_ROW;
  popup_measure(menu);
  popup_layout(menu);
}
static enum view_menu_page popup_parent(enum view_menu_page page, int *row) {
  for (int p = VIEW_MENU_TOOLS; p < VIEW_MENU_PAGE_COUNT; p++) {
    const struct view_menu_group *group = view_menu_group(p);
    for (size_t i = 0; i < group->count; i++) {
      if (group->items[i].submenu == page) {
        if (row)
          *row = (int)i;
        return (enum view_menu_page)p;
      }
    }
  }
  return VIEW_MENU_NONE;
}
static void popup_back(struct view_popup *menu) {
  if (!popup_has_back(menu))
    return;
  int row;
  enum view_menu_page parent = popup_parent(menu->page, &row);
  if (parent) {
    popup_page(menu, parent);
    popup_select(menu, row + popup_has_back(menu));
  }
}
static int popup_choose(struct view_popup *menu, int row, int submenu_only) {
  if (!submenu_only && row == 0 && popup_has_back(menu)) {
    popup_back(menu);
    return 0;
  }
  const struct view_menu_item *item = popup_item(menu, row);
  if (!item)
    return 0;
  if (item->submenu) {
    popup_page(menu, item->submenu);
    popup_select(menu, 0);
    return 0;
  }
  if (submenu_only || !view_menu_enabled(item->key))
    return 0;
  menu->open = 0;
  return item->key;
}

int view_popup_key(struct view_popup *menu, int key) {
  if (key == K_UP || key == K_DOWN)
    popup_step(menu, key == K_DOWN ? 1 : -1);
  else if (key == K_HOME || key == K_END) {
    menu->row = NO_ROW;
    popup_step(menu, key == K_HOME ? 1 : -1);
  } else if (key == 27)
    menu->open = 0;
  else if (key == K_LEFT || key == '\b' || key == 127)
    popup_back(menu);
  else if (key == K_RIGHT || key == '\r' || key == '\n' || key == ' ')
    return popup_choose(menu, menu->row, key == K_RIGHT);
  return 0;
}

int view_popup_button(struct view_popup *menu, int down, double x, double y) {
  int row = view_popup_at(menu, x, y);
  if (down) {
    if (x < menu->x || x >= menu->x + menu->w || y < menu->y || y >= menu->y + menu->h)
      menu->open = 0;
    menu->pressed = row;
  } else {
    int pressed = menu->pressed;
    menu->pressed = NO_ROW;
    if (row == pressed)
      return popup_choose(menu, row, 0);
  }
  return 0;
}

#ifdef HAVE_PANGOCAIRO
struct menu_font {
  cairo_surface_t *surface;
  cairo_t *context;
  PangoLayout *layout;
  int scale;
};
#endif
struct canvas {
  uint32_t *pixels;
  int stride, scale, left, top, right, bottom;
#ifdef HAVE_PANGOCAIRO
  struct menu_font *font;
  const char *logical_font;
#endif
};

#ifdef HAVE_PANGOCAIRO
static void font_open(struct canvas *c, struct menu_font *font, int height, int px) {
  cairo_surface_t *surface = cairo_image_surface_create_for_data((unsigned char *)c->pixels, CAIRO_FORMAT_RGB24,
                                                                 c->stride, height, c->stride * 4);
  cairo_t *cr = cairo_create(surface);
  if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    return;
  }
  cairo_font_options_t *options = cairo_font_options_create();
  cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  cairo_set_font_options(cr, options);
  cairo_font_options_destroy(options);
  PangoLayout *layout = pango_cairo_create_layout(cr);
  int font_scale = c->logical_font ? 1 : c->scale;
  PangoFontDescription *description =
      pango_font_description_from_string(c->logical_font ? c->logical_font : view_theme_font());
  pango_font_description_set_absolute_size(description, (double)px * font_scale * PANGO_SCALE);
  pango_layout_set_font_description(layout, description);
  pango_font_description_free(description);
  *font = (struct menu_font){surface, cr, layout, font_scale};
  c->font = font;
}
static void font_close(struct canvas c) {
  struct menu_font *font = c.font;
  if (!font)
    return;
  g_object_unref(font->layout);
  cairo_destroy(font->context);
  cairo_surface_flush(font->surface);
  cairo_surface_destroy(font->surface);
}
static void rgb(cairo_t *cr, uint32_t color) {
  cairo_set_source_rgb(cr, (color >> 16 & 255) / 255., (color >> 8 & 255) / 255., (color & 255) / 255.);
}
#endif

static void box(struct canvas c, int x, int y, int w, int h, uint32_t color) {
  int x0 = c.left + x * c.scale, y0 = c.top + y * c.scale;
  int x1 = x0 + w * c.scale, y1 = y0 + h * c.scale;
  int left = c.left > 0 ? c.left : 0, top = c.top > 0 ? c.top : 0;
  x0 = x0 < left ? left : x0;
  x1 = x1 > c.right ? c.right : x1;
  y0 = y0 < top ? top : y0;
  y1 = y1 > c.bottom ? c.bottom : y1;
  if (x0 >= x1 || y0 >= y1)
    return;
#ifdef HAVE_PANGOCAIRO
  if (c.font) {
    cairo_t *cr = c.font->context;
    rgb(cr, color);
    cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
    cairo_fill(cr);
    return;
  }
#endif
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++)
      c.pixels[(size_t)j * c.stride + i] = color;
}

static int text_width(struct canvas c, const char *label, int dot) {
#ifdef HAVE_PANGOCAIRO
  if (c.font) {
    PangoLayout *layout = c.font->layout;
    int width;
    pango_layout_set_width(layout, -1);
    pango_layout_set_text(layout, label, -1);
    pango_layout_get_pixel_size(layout, &width, NULL);
    return (width + c.font->scale - 1) / c.font->scale;
  }
#else
  (void)c;
#endif
  int n = (int)strlen(label);
  return n ? (6 * n - 1) * dot : 0;
}

static void text_cell(struct canvas c, int x, int y, int w, int h, const char *label, int dot, int centered,
                      uint32_t color) {
  if (w <= 0 || !*label)
    return;
#ifdef HAVE_PANGOCAIRO
  if (c.font) {
    cairo_t *cr = c.font->context;
    PangoLayout *layout = c.font->layout;
    int font_scale = c.font->scale;
    pango_layout_set_text(layout, label, -1);
    pango_layout_set_width(layout, w * font_scale * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(layout, centered ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    int left = c.left + x * c.scale, top = c.top + y * c.scale;
    cairo_save(cr);
    cairo_rectangle(cr, c.left, c.top, c.right - c.left, c.bottom - c.top);
    cairo_clip(cr);
    cairo_rectangle(cr, left, top, w * c.scale, h * c.scale);
    cairo_clip(cr);
    rgb(cr, color);
    cairo_translate(cr, left, top);
    cairo_scale(cr, c.scale / font_scale, c.scale / font_scale);
    cairo_move_to(cr, c.logical_font && ink.x < 0 ? -ink.x : 0, (h * font_scale - logical.height) / 2);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);
    return;
  }
#endif
  int n = (int)strlen(label), capacity = (w / dot + 1) / 6;
  int visible = n < capacity ? n : capacity;
  if (centered && visible)
    x += (w - (6 * visible - 1) * dot) / 2;
  y += (h - 7 * dot) / 2;
  for (int k = 0; k < visible; k++, x += 6 * dot) {
    const uint8_t *glyph = imtools_glyph(n > capacity && k >= capacity - 3 ? '.' : label[k]);
    if (!glyph)
      continue;
    for (int j = 0; j < 7; j++)
      for (int i = 0; i < 5; i++)
        if (glyph[j] & (16 >> i))
          box(c, x + dot * i, y + dot * j, dot, dot, color);
  }
}
static void chevron(struct canvas c, int x, int y, int direction, uint32_t color) {
  for (int i = 0; i < 5; i++) {
    box(c, x + direction * i, y + i, 2, 2, color);
    box(c, x + direction * i, y + 8 - i, 2, 2, color);
  }
}

static void checkmark(struct canvas c, int x, int y, uint32_t color) {
  for (int i = 0; i < 3; i++)
    box(c, x + i, y + 3 + i, 2, 2, color);
  for (int i = 0; i < 6; i++)
    box(c, x + 3 + i, y + 5 - i, 2, 2, color);
}

static int popup_text_width(struct canvas c, const char *label) {
#ifdef HAVE_PANGOCAIRO
  if (c.font) {
    PangoLayout *layout = c.font->layout;
    PangoRectangle ink, logical;
    pango_layout_set_width(layout, -1);
    pango_layout_set_text(layout, label, -1);
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    int right = ink.x + ink.width;
    return (right > logical.width ? right : logical.width) - (ink.x < 0 ? ink.x : 0);
  }
#endif
  return text_width(c, label, 1);
}

struct popup_widths {
  int plain, submenu, command, shortcut;
};

static int popup_width(struct popup_widths widths, int factor) {
  int width = widths.plain * factor;
  int submenu = widths.submenu * factor + COLUMN_GAP + CHEVRON_WIDTH;
  int command = (widths.command + widths.shortcut) * factor + COLUMN_GAP;
  if (widths.submenu && submenu > width)
    width = submenu;
  if (widths.command && command > width)
    width = command;
  return LABEL_START + width + RIGHT_INSET;
}

static void popup_measure(struct view_popup *menu) {
  struct canvas c = {.scale = 1};
  int bitmap = 1;
#ifdef HAVE_PANGOCAIRO
  // Shape text in logical pixels so buffer scaling leaves the layout and hit boxes unchanged.
  uint32_t pixel;
  struct menu_font font;
  snprintf(menu->font, sizeof menu->font, "%s", view_theme_font());
  c.logical_font = menu->font;
  c.pixels = &pixel;
  c.stride = 1;
  font_open(&c, &font, 1, MENU_FONT_PX);
  bitmap = !c.font;
#endif
  struct popup_widths widths = {0};
  if (popup_has_back(menu)) {
    int row;
    enum view_menu_page parent = popup_parent(menu->page, NULL);
    enum view_menu_page grandparent = popup_parent(parent, &row);
    const char *label = grandparent ? view_menu_group(grandparent)->items[row].label : "Menu";
    snprintf(menu->back, sizeof menu->back, "Back to %s", label);
    widths.plain = popup_text_width(c, menu->back);
  }
  const struct view_menu_group *group = view_menu_group(menu->page);
  for (size_t i = 0; i < group->count; i++) {
    const struct view_menu_item *item = &group->items[i];
    int *column = &widths.plain;
    if (item->submenu)
      column = &widths.submenu;
    else if (item->shortcut && *item->shortcut) {
      column = &widths.command;
      int shortcut = popup_text_width(c, item->shortcut);
      if (shortcut > widths.shortcut)
        widths.shortcut = shortcut;
    }
    int label = popup_text_width(c, item->label);
    if (label > *column)
      *column = label;
  }
  int extra = menu->page == VIEW_MENU_BRUSH_TYPE ? PREVIEW_WIDTH + COLUMN_GAP : 0;
  menu->content_width = popup_width(widths, bitmap ? 2 : 1) + extra;
  menu->compact_width = bitmap ? popup_width(widths, 1) + extra : 0;
  menu->shortcut_width = widths.shortcut * (bitmap ? 2 : 1);
#ifdef HAVE_PANGOCAIRO
  font_close(c);
#endif
}

void view_popup_draw(const struct view_popup *menu, uint32_t *pixels, int w, int h, int scale) {
  if (!menu->open)
    return;
  const ViewTheme *theme = view_theme();
  int x1 = (menu->x + menu->w) * scale, y1 = (menu->y + menu->h) * scale;
  struct canvas c = {.pixels = pixels,
                     .stride = w,
                     .scale = scale,
                     .left = menu->x * scale,
                     .top = menu->y * scale,
                     .right = x1 < w ? x1 : w,
                     .bottom = y1 < h ? y1 : h};
  int count = popup_count(menu), rows = popup_visible(menu);
#ifdef HAVE_PANGOCAIRO
  struct menu_font font;
  c.logical_font = menu->font;
  font_open(&c, &font, h, MENU_FONT_PX);
#endif
  box(c, 0, 0, menu->w, menu->h, theme->border);
  box(c, 1, 1, menu->w - 2, menu->h - 2, theme->panel);
  int compact = menu->bitmap_dot == 1;
  int key_width = compact ? menu->shortcut_width / 2 : menu->shortcut_width;
  int end = menu->w - RIGHT_INSET, key_x = end - key_width;
  int width = compact ? menu->compact_width : menu->content_width;
  int previews = menu->page == VIEW_MENU_BRUSH_TYPE && end - LABEL_START >= PREVIEW_WIDTH + COLUMN_GAP + 42;
  int show_keys = menu->w == width || key_x - COLUMN_GAP - LABEL_START >= 36;
  for (int i = 0; i < rows && menu->scroll + i < count; i++) {
    int row = menu->scroll + i, y = PAD + i * ROW_HEIGHT;
    int enabled = popup_enabled(menu, row);
    int selected = enabled && row == menu->row;
    uint32_t ink = selected ? theme->selection_text : theme->text;
    uint32_t secondary = selected ? theme->selection_text : theme->muted;
    if (selected)
      box(c, PAD, y, menu->w - 2 * PAD, ROW_HEIGHT, theme->selection);
    const struct view_menu_item *item = popup_item(menu, row);
    int right = previews && item ? end - PREVIEW_WIDTH - COLUMN_GAP : end;
    if (!item)
      chevron(c, 13, y + (ROW_HEIGHT - 10) / 2, -1, selected ? ink : theme->accent);
    else if (item->submenu) {
      chevron(c, end - CHEVRON_WIDTH, y + (ROW_HEIGHT - 10) / 2, 1, secondary);
      right -= CHEVRON_WIDTH + COLUMN_GAP;
    } else {
      if (view_menu_checked(item))
        checkmark(c, 7, y + (ROW_HEIGHT - 7) / 2, selected ? ink : theme->accent);
      if (show_keys && item->shortcut && *item->shortcut) {
        text_cell(c, key_x, y, key_width, ROW_HEIGHT, item->shortcut, menu->bitmap_dot, 0, secondary);
        right = key_x - COLUMN_GAP;
      }
    }
    text_cell(c, LABEL_START, y, right - LABEL_START, ROW_HEIGHT, item ? item->label : menu->back, menu->bitmap_dot, 0,
              enabled ? ink : theme->muted);
  }
  if (rows < count && menu->h > 4) {
    int rail = menu->h - 4;
    box(c, menu->w - 4, 2, 2, rail, theme->control);
    box(c, menu->w - 4, 2 + menu->scroll * rail / count, 2, rows * rail / count, theme->muted);
  }
#ifdef HAVE_PANGOCAIRO
  font_close(c);
#endif
  if (previews) {
    int px = c.left + (end - PREVIEW_WIDTH) * scale;
    int pw = PREVIEW_WIDTH * scale;
    for (int i = 0; i < rows && menu->scroll + i < count; i++) {
      int row = menu->scroll + i, py = c.top + (PAD + i * ROW_HEIGHT + 1) * scale;
      int ph = (ROW_HEIGHT - 2) * scale;
      const struct view_menu_item *item = popup_item(menu, row);
      if (!item || px < 0 || px + pw > c.right || py < 0 || py + ph > c.bottom)
        continue;
      uint32_t bg = row == menu->row ? theme->selection : theme->panel;
      uint32_t rgba = view_brush_color();
      if (!(rgba & 255) || (rgba >> 8) == bg)
        rgba = (row == menu->row ? theme->selection_text : theme->text) << 8 | 255;
      view_brush_preview(pixels, w, px, py, pw, ph, item->key - K_BRUSH_TYPE_BASE, 5, rgba, bg, scale);
    }
  }
}

struct color_layout {
  int x, y, w, h, inset, width, swatch, swatch_y, field_y, field_h, field_w, apply_x, apply_y, hint_y;
};

static struct color_layout color_layout(int w, int h, int scale) {
  w /= scale;
  h /= scale;
  struct color_layout l = {.w = w < VIEW_COLOR_PICKER_WIDTH ? w : VIEW_COLOR_PICKER_WIDTH};
  l.inset = l.w < 200 ? 6 : 12;
  l.width = l.w - 2 * l.inset;
  int stacked = l.w < 200 && h >= 96;
  int gap = l.w < 200 ? 3 : 6;
  l.swatch = (l.width - 7 * gap) / 8;
  if (l.swatch < 1)
    l.swatch = 1;
  l.field_h = h < 80 ? 18 : 24;
  int controls = l.swatch + gap + 1 + l.field_h + stacked * (l.field_h + gap);
  int hint = h >= controls + 64 ? 30 : 0;
  l.swatch_y = h - controls - hint - 6;
  if (l.swatch_y > 34)
    l.swatch_y = 34;
  if (l.swatch_y < 1)
    l.swatch_y = 1;
  l.h = l.swatch_y + controls + hint + 6;
  if (l.h > h)
    l.h = h;
  l.x = (w - l.w) / 2;
  l.y = (h - l.h) / 2;
  l.field_y = l.swatch_y + l.swatch + gap + 1;
  int apply_w = l.width < 185 ? l.width / 3 : 80;
  l.field_w = stacked ? l.width : l.width - apply_w - l.inset;
  l.apply_x = stacked ? l.inset : l.w - l.inset - apply_w;
  l.apply_y = l.field_y + stacked * (l.field_h + gap);
  l.hint_y = hint ? l.apply_y + l.field_h + 6 : 0;
  return l;
}

static int swatch_x(struct color_layout l, int i) { return l.inset + i * (l.width - l.swatch) / 7; }

void view_color_open(struct view_color_picker *picker) {
  *picker = (struct view_color_picker){.open = 1};
  snprintf(picker->hex, sizeof picker->hex, "%08x", (unsigned)view_color_initial());
}

static void apply_color(struct view_color_picker *picker) {
  size_t digits = strlen(picker->hex);
  if (digits != 6 && digits != 8)
    return;
  uint32_t value = (uint32_t)strtoul(picker->hex, NULL, 16);
  view_color_accept(digits == 6 ? (value << 8) | 0xff : value);
  view_color_dismiss(picker);
}

void view_color_dismiss(struct view_color_picker *picker) {
  if (picker->open) {
    view_color_cancel();
    picker->open = 0;
  }
}

void view_color_key(struct view_color_picker *picker, int key) {
  if (key == 27)
    view_color_dismiss(picker);
  else if (key == '\r' || key == '\n')
    apply_color(picker);
  else if (key == '\b' || key == 127) {
    if (picker->digits)
      picker->hex[--picker->digits] = 0;
    else
      picker->hex[0] = 0;
  } else if (picker->digits < 8 &&
             ((key >= '0' && key <= '9') || (key >= 'a' && key <= 'f') || (key >= 'A' && key <= 'F'))) {
    picker->hex[picker->digits++] = (char)key;
    picker->hex[picker->digits] = 0;
  }
}

void view_color_click(struct view_color_picker *picker, int w, int h, int scale, double x, double y) {
  struct color_layout l = color_layout(w, h, scale);
  x = x / scale - l.x;
  y = y / scale - l.y;
  if (x < 0 || y < 0 || x >= l.w || y >= l.h) {
    view_color_dismiss(picker);
  } else if (y >= l.swatch_y && y < l.swatch_y + l.swatch) {
    for (int i = 0; i < 8; i++)
      if (x >= swatch_x(l, i) && x < swatch_x(l, i) + l.swatch) {
        view_color_accept(view_theme_swatches()[i]);
        view_color_dismiss(picker);
        break;
      }
  } else if (x >= l.apply_x && x < l.w - l.inset && y >= l.apply_y && y < l.apply_y + l.field_h)
    apply_color(picker);
}

void view_color_draw(const struct view_color_picker *picker, uint32_t *pixels, int w, int h, int scale) {
  if (!picker->open)
    return;
  const ViewTheme *theme = view_theme();
  const uint32_t *swatches = view_theme_swatches();
  struct color_layout l = color_layout(w, h, scale);
  struct canvas c = {.pixels = pixels,
                     .stride = w,
                     .scale = scale,
                     .left = l.x * scale,
                     .top = l.y * scale,
                     .right = (l.x + l.w) * scale,
                     .bottom = (l.y + l.h) * scale};
#ifdef HAVE_PANGOCAIRO
  struct menu_font font;
  font_open(&c, &font, h, l.w < 180 ? 12 : 14);
#endif
  box(c, 0, 0, l.w, l.h, theme->border);
  box(c, 1, 1, l.w - 2, l.h - 2, theme->panel);
  int dot = l.w < 200 ? 1 : 2;
  if (l.swatch_y >= 18)
    text_cell(c, l.inset, 2, l.width, l.swatch_y - 2, view_color_title(), dot, 0, theme->text);
  for (int i = 0; i < 8; i++) {
    int a = swatch_x(l, i);
    box(c, a, l.swatch_y, l.swatch, l.swatch, theme->border);
    box(c, a + 1, l.swatch_y + 1, l.swatch - 2, l.swatch - 2, swatches[i] >> 8);
  }
  int prefix_w = text_width(c, "#", dot), apply_w = l.w - l.inset - l.apply_x;
  box(c, l.inset, l.field_y, l.field_w, l.field_h, theme->control);
  text_cell(c, l.inset + 6, l.field_y, prefix_w, l.field_h, "#", dot, 0, theme->accent);
  text_cell(c, l.inset + 8 + prefix_w, l.field_y, l.field_w - 14 - prefix_w, l.field_h, picker->hex, dot, 0,
            theme->text);
  box(c, l.apply_x, l.apply_y, apply_w, l.field_h, theme->selection);
  text_cell(c, l.apply_x, l.apply_y, apply_w, l.field_h, "Apply", dot, 1, theme->selection_text);
  if (l.hint_y)
    text_cell(c, l.inset, l.hint_y, l.width, 24, "RRGGBB or RRGGBBAA", dot, 0, theme->muted);
#ifdef HAVE_PANGOCAIRO
  font_close(c);
#endif
}
#endif
