#ifndef IM_VIEW_THEME_H
#define IM_VIEW_THEME_H
#include <stdint.h>

typedef enum { VIEW_APPEARANCE_SYSTEM, VIEW_APPEARANCE_LIGHT, VIEW_APPEARANCE_DARK } ViewAppearance;

typedef struct {
  uint32_t canvas, panel, control, hover, text, muted, border, accent, selection, selection_text;
  uint32_t red, orange, yellow, green, blue, purple;
  uint32_t swatch_extra[4];
  int extra_count, dark, high_contrast, reduced_motion;
} ViewTheme;

ViewAppearance view_theme_mode(void);
void view_theme_set_mode(ViewAppearance mode);
void view_theme_bind(void (*refresh)(void *), void *context);
const ViewTheme *view_theme(void);
int view_theme_reduced_motion(void);
unsigned view_theme_revision(void);
const char *view_theme_font(void);
void view_theme_set_font(const char *pango_description);
void view_theme_refresh(void);
ViewTheme view_theme_base(int dark);
int view_theme_publish(const ViewTheme *colors);
uint32_t view_theme_mix(uint32_t a, uint32_t b, int percent_b);
uint32_t view_theme_ink(uint32_t background);
uint32_t view_theme_text_on(uint32_t background, uint32_t preferred);
const uint32_t *view_theme_swatches(void); // The RGBA swatches start with black and white, then use system colors.
int view_theme_swatch_count(void);

#endif
