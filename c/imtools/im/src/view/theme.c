#include "theme.h"
#include <math.h>
#include <string.h>

static const ViewTheme light = {
    .canvas = 0xe5e5e7,
    .panel = 0xf6f6f7,
    .control = 0xffffff,
    .hover = 0xe2e5e9,
    .text = 0x202124,
    .muted = 0x575c62,
    .border = 0x969ba2,
    .accent = 0x2463aa,
    .selection = 0x2463aa,
    .selection_text = 0xffffff,
    .red = 0xca3544,
    .orange = 0xc46820,
    .yellow = 0xdbae35,
    .green = 0x308556,
    .blue = 0x3077ca,
    .purple = 0x8959a8,
};
static const ViewTheme dark = {
    .canvas = 0x202124,
    .panel = 0x2d2e30,
    .control = 0x37393d,
    .hover = 0x484c51,
    .text = 0xf5f5f6,
    .muted = 0xb7bbc2,
    .border = 0x747880,
    .accent = 0x89b8f0,
    .selection = 0x426795,
    .selection_text = 0xffffff,
    .red = 0xf06d77,
    .orange = 0xe89552,
    .yellow = 0xeaca71,
    .green = 0x70c295,
    .blue = 0x73a9e6,
    .purple = 0xc196d8,
    .dark = 1,
};
static ViewTheme active;
static uint32_t swatches[16];
static int swatch_count;
static unsigned revision;
static int initialized;
static ViewAppearance mode;
static char font[256] = "Sans";
static void (*refresh_theme)(void *);
static void *refresh_context;

uint32_t view_theme_mix(uint32_t a, uint32_t b, int percent_b) {
  uint32_t color = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    unsigned x = (a >> shift) & 255, y = (b >> shift) & 255;
    color |= ((x * (100 - percent_b) + y * percent_b + 50) / 100) << shift;
  }
  return color;
}

static double linear_channel(unsigned channel) {
  double v = (channel & 255) / 255.;
  return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4);
}

static double contrast_luminance(uint32_t color) {
  return .05 + .2126 * linear_channel(color >> 16) + .7152 * linear_channel(color >> 8) + .0722 * linear_channel(color);
}

uint32_t view_theme_ink(uint32_t color) {
  double luminance = contrast_luminance(color);
  return luminance * luminance < .0525 ? 0xffffff : 0;
}

uint32_t view_theme_text_on(uint32_t background, uint32_t preferred) {
  double bg = contrast_luminance(background), fg = contrast_luminance(preferred);
  if (fg >= 4.5 * bg || bg >= 4.5 * fg)
    return preferred;
  return bg * bg < .0525 ? 0xffffff : 0;
}

ViewTheme view_theme_base(int is_dark) { return is_dark ? dark : light; }

int view_theme_publish(const ViewTheme *theme) {
  ViewTheme colors = *theme;
  colors.selection_text = view_theme_text_on(colors.selection, colors.selection_text);
  if (initialized && !memcmp(&active, &colors, sizeof active))
    return 0;
  active = colors;
  initialized = 1;
  revision++;
  uint32_t rgb[] = {0x000000,    0xffffff,      theme->red,    theme->orange, theme->yellow,  theme->green,
                    theme->blue, theme->purple, theme->accent, theme->muted,  theme->control, theme->text};
  swatch_count = sizeof rgb / sizeof *rgb;
  for (int i = 0; i < swatch_count; i++)
    swatches[i] = rgb[i] << 8 | 255;
  for (int i = 0; i < theme->extra_count && i < 4; i++)
    swatches[swatch_count++] = theme->swatch_extra[i] << 8 | 255;
  return 1;
}

const ViewTheme *view_theme(void) {
  if (!initialized)
    view_theme_publish(mode == VIEW_APPEARANCE_DARK ? &dark : &light);
  return &active;
}

const uint32_t *view_theme_swatches(void) {
  view_theme();
  return swatches;
}

int view_theme_reduced_motion(void) { return view_theme()->reduced_motion; }

int view_theme_swatch_count(void) {
  view_theme();
  return swatch_count;
}

ViewAppearance view_theme_mode(void) { return mode; }

unsigned view_theme_revision(void) { return revision; }

const char *view_theme_font(void) { return font; }

void view_theme_set_font(const char *name) {
  if (!name || !*name || strlen(name) >= sizeof font)
    name = "Sans";
  if (strcmp(name, font)) {
    memcpy(font, name, strlen(name) + 1);
    revision++;
  }
}

void view_theme_refresh(void) {
  if (refresh_theme)
    refresh_theme(refresh_context);
  else
    view_theme_publish(mode == VIEW_APPEARANCE_DARK ? &dark : &light);
}

void view_theme_set_mode(ViewAppearance value) {
  if ((unsigned)value > VIEW_APPEARANCE_DARK || mode == value)
    return;
  mode = value;
  view_theme_refresh();
}

void view_theme_bind(void (*refresh)(void *), void *context) {
  refresh_theme = refresh;
  refresh_context = context;
  if (refresh)
    refresh(context);
}
