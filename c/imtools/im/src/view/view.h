#ifndef VIEW_H
#define VIEW_H
#include <stddef.h>
#include <stdint.h>

enum {
  K_LEFT = 0x110000,
  K_RIGHT,
  K_UP,
  K_DOWN,
  K_HOME,
  K_END,
  K_COPY,
  K_UNDO,
  K_REDO,
  K_BRUSH_COLOR,
  K_FAVORITE_ADD,
  K_FAVORITE_REMOVE,
  K_BRUSH_TYPE_BASE,
  K_PAINT_DOCK = 0x110080,
  K_APPEARANCE_SYSTEM,
  K_APPEARANCE_LIGHT,
  K_APPEARANCE_DARK,
  K_PALETTE_CREATE,
  K_PALETTE_ADD,
  K_PALETTE_REMOVE,
  K_CAPTURE_REGION = 0x1100c0,
  K_CAPTURE_ALL,
  K_CAPTURE_COLOR,
  K_FEEDBACK_AUTO,
  K_FEEDBACK_STATIC,
  K_FEEDBACK_OFF,
  K_SHOW_BOUNDS,
  K_BRUSH_PICKER,
  K_PALETTE_PICK_ADD,
  K_PALETTE_DELETE,
  K_PALETTE_ADD_MENU,
  K_PALETTE_EDIT,
  K_PALETTE_SAMPLE_ADD,
  K_PALETTE_SAMPLE_EDIT,
  K_EXPORT_FORMAT_BASE = 0x110300,
  K_BRUSH_SMALLER = 0x110400,
  K_BRUSH_LARGER,
  K_BLUR_SMALLER,
  K_BLUR_LARGER,
  K_BLUR_RADIUS_BASE = 0x111000,
  K_BLUR_METHOD_BASE = 0x113000
};
enum {
  VIEW_EXPORT = 2,
  VIEW_HELP,
  VIEW_FULLSCREEN,
  VIEW_COPY,
  VIEW_BRUSH_COLOR,
  VIEW_PAINT_DOCK,
  VIEW_BRUSH_PICKER,
  VIEW_ADD_MENU
};
static inline int view_restore_key(int k) {
  return k == K_UNDO || k == K_REDO || k == 27 || k == 'u' || k == 'U' || k == 'y' || k == 'Y';
}
enum {
  VIEW_POINTER_DOWN,
  VIEW_POINTER_MOVE,
  VIEW_POINTER_UP,
  VIEW_POINTER_CANCEL,
  VIEW_POINTER_PAN_DOWN,
  VIEW_POINTER_PRESSURE_DOWN
};
enum { VIEW_TOOL_PAN, VIEW_TOOL_CROP, VIEW_TOOL_BRUSH, VIEW_TOOL_BLUR, VIEW_TOOL_REDACT };
// Accepts ASCII or K_* keys. Returns -1 to quit, 1 to redraw, 0 if ignored, or a VIEW_* action.
int view_key(int key);
int view_tool(void);
int view_brush_type(void);
int view_palette_key_enabled(int key);
int view_feedback_checked(int key);
int view_can_undo(void);
int view_can_redo(void);
uint32_t view_brush_color(void); // Returns the color as 0xRRGGBBAA.
void view_set_brush_color(uint32_t rgba);
uint32_t view_color_initial(void);
const char *view_color_title(void);
int view_color_sampling(void);
void view_color_cancel(void);
void view_color_accept(uint32_t rgba);
int view_paint_context(int floating, double x, double y);
int view_brush_size(void); // Returns the diameter in image pixels.
void view_set_brush_size(int size);
int view_blur_radius(void);
int view_blur_method(void);
uint32_t view_redact_color(void);
void view_config_setting(const char *key, const char *value);
void view_drag(double dx, double dy);
// Pointer coordinates are device pixels from the top-left corner. Both calls return a menu key or zero.
int view_pointer(int phase, double x, double y);
// Pass normalized pressure or a negative value when unavailable. PRESSURE_DOWN enables touchpad onset sampling;
// pass pressure on subsequent moves only when a sample is available.
int view_pointer_sample(int phase, double x, double y, double time_ms, double pressure);
int view_hover(double x, double y);
void view_zoom(double factor, double x, double y);
void view_ui_scale(double scale);
void view_resize(int w, int h);
int view_can_browse(void);
int view_thumbnails(void);
int view_controls_over(double x, double y);
int view_controls_scroll(double x, double y, double steps);
int view_work_pending(void);
int view_work_changed(void);
enum { VIEW_WORK_TICK_MS = 33, VIEW_WORK_NOTICE = 2 };
// The framebuffer stores 0x00RRGGBB pixels with a stride of w pixels.
void view_render(uint32_t *fb, int w, int h);
typedef struct {
  int x, y, w, h;
} ViewRect;
typedef struct {
  uint64_t scene, content, shelf, notice_generation;
  unsigned notice_theme;
  int w, h, canvas_h, gallery;
  double cursor_x, cursor_y;
  int cursor_size;
  ViewRect cursor, notice;
} ViewPresentation;
typedef struct {
  struct view_saved_pixel *saved;
  size_t count, capacity;
  uint32_t *frame;
  uint32_t *notice_pixels;
  size_t notice_capacity;
  uint64_t scene;
  ViewPresentation rendered;
} ViewBacking;
// Keep one zero-initialized backing per framebuffer. Clear backing->scene after writing to the framebuffer externally.
void view_render_backing(ViewBacking *backing, uint32_t *fb, int w, int h);
void view_backing_close(ViewBacking *backing);
enum { VIEW_DAMAGE_MAX = 6 };
ViewRect view_rect_union(ViewRect a, ViewRect b);
int view_rect_overlap(ViewRect a, ViewRect b);
int view_same_notice(const ViewPresentation *a, const ViewPresentation *b);
ViewRect view_canvas_damage(const ViewPresentation *before, const ViewPresentation *after);
// Compute pending window damage before the backing is rendered.
int view_current_damage(const ViewPresentation *shown, int w, int h, ViewRect damage[VIEW_DAMAGE_MAX]);
int view_presentation_damage(const ViewPresentation *shown, const ViewPresentation *next,
                             ViewRect damage[VIEW_DAMAGE_MAX]);
int view_hover_damage(double x, double y, ViewRect damage[VIEW_DAMAGE_MAX]);
int view_notice_damage(const ViewPresentation *shown, ViewRect damage[VIEW_DAMAGE_MAX]);
int view_paint_visible(void);
int view_paint_detached(void);
int view_add_anchor(int floating, ViewRect *rect);
int view_brush_anchor(int floating, double x, double y, ViewRect *rect);
void view_paint_set_detached(int detached);
int view_paint_grip(double x, double y);
int view_paint_dock_target(double x, double y); // Takes main-window device coordinates.
void view_paint_drop_hint(int show);
int view_paint_height(int w, double scale); // Returns the preferred content height in device pixels.
void view_paint_render(uint32_t *fb, int w, int h, double scale);
int view_paint_pointer(int phase, double x, double y); // Returns a menu key or zero for floating-window input.
int view_paint_hover(double x, double y);
int view_paint_scroll(double x, double y, double steps);
size_t view_framebuffer_bytes(int w, int h); // Returns zero for invalid or overflowing dimensions.
// If allocation fails, the framebuffer and capacity stay unchanged.
int view_framebuffer(uint32_t **fb, size_t *capacity, int w, int h);
const char *view_title(void);
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
int view_clipboard_owner_start(const uint8_t *data, size_t size, const char *protocol);
int view_clipboard_owner_run(const char *protocol);
enum { VIEW_ICON_EDGE = 256 };
uint8_t *view_icon_rgba(void); // The caller frees the icon pixels.
#endif
const char *view_help(void);
void view_image_size(int *w, int *h);
// Returns borrowed straight RGBA8 pixels valid until the next edit or load.
const uint8_t *view_image_rgba(int *w, int *h);
int view_copy_png(uint8_t **data, size_t *size); // Returns zero on success. The caller frees the PNG.
void view_copy_status(int copied);
// Acknowledge a pst handoff after the first frame succeeds.
void view_ready(void);
void view_unload(void);
int view_selection(int *x, int *y, int *w, int *h); // Reports half-open bounds in image pixels.
const char *view_format_label(int fmt);
const char *view_export_extension(void);
int view_export(const char *path); // Creates the selected format exclusively.
// Uses IM_VIEW_EXPORT or a numbered file in the current directory.
int view_export_default(void);
const char *view_status(void);

int view_cocoa(void), view_win32(void), view_x11(void), view_wayland(void);
#endif
