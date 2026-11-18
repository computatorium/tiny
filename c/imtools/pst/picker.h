#ifndef PST_PICKER_H
#define PST_PICKER_H

#include "geometry.h"

enum { PICK_CANCEL, PICK_REGION, PICK_WINDOW, PICK_COLOR };
typedef enum { PICK_SCREENSHOT, PICK_RECORDING, PICK_SAMPLE } PickMode;
enum { K_ESC = 1, K_ENTER, K_SPACE, K_LEFT, K_RIGHT, K_UP, K_DOWN };
enum { PICKER_EVENT_BATCH = 64 };

typedef struct {
  Box r[64];
  int n;
} Boxes;

typedef struct {
  Box view, region;
  double scale;
  int width, height, unit, result, window;
  uint32_t *pixels; // Pixels use top-down BGRX rows.
  Boxes damage;
  bool dirty, done;
} Picker;

typedef struct {
  uint32_t panel, border, text, accent;
} PickerStyle;

enum { PICKER_GLYPHS = 95 };
typedef struct {
  uint32_t *pixels;
  int cell, height, advance[PICKER_GLYPHS];
} PickerFont;
typedef bool (*PickerFontLoader)(PickerFont *, double);

bool picker_font_alloc(PickerFont *font, int cell, int height);
void picker_set_style(PickerStyle style, PickerFontLoader loader);
void picker_set_screen_scale(Box desktop, double scale);
void picker_set_motion(bool allowed);
int picker_motion_ms(void);
void picker_tick(void);

extern Picker picker;

// The picker borrows the front-to-back window list until close.
bool picker_open(Image frame, Box view, const Win *windows, int nwins, const Box *screens, int nscreens, PickMode mode,
                 bool cuts_windows);
void picker_close(void);
Box picker_box(Box logical);
Box picker_desktop_box(Box pixels);
void picker_move(double x, double y);
void picker_press(void);
void picker_release(void);
void picker_key(int key);
void picker_finish(int result);
uint32_t picker_color(void);
void picker_draw(void);
void picker_damage(Box b);
void add_box(Boxes *boxes, Box b);

#endif
