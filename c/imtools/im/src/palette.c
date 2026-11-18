#include "palette.h"
#include "edit.h"
#include <string.h>

const char *const im_quantizer_names[IM_QUANT_COUNT] = {
    [IM_QUANT_MEDIAN] = "median-cut",
    [IM_QUANT_WU] = "wu",
    [IM_QUANT_KMEANS] = "kmeans",
    [IM_QUANT_POPULARITY] = "popularity",
};
const char *const im_dither_names[IM_DITHER_COUNT] = {
    [IM_DITHER_NONE] = "none",
    [IM_DITHER_BAYER2] = "bayer2",
    [IM_DITHER_BAYER4] = "bayer4",
    [IM_DITHER_BAYER8] = "bayer8",
    [IM_DITHER_RANDOM] = "random",
    [IM_DITHER_FS] = "floyd-steinberg",
    [IM_DITHER_ATKINSON] = "atkinson",
    [IM_DITHER_JJN] = "jarvis-judice-ninke",
    [IM_DITHER_STUCKI] = "stucki",
    [IM_DITHER_BURKES] = "burkes",
    [IM_DITHER_SIERRA] = "sierra",
    [IM_DITHER_SIERRA2] = "sierra-two-row",
    [IM_DITHER_SIERRA_LITE] = "sierra-lite",
};

static int find_name(const char *name, const char *const *names, int count) {
  for (int i = 0; i < count; i++)
    if (!strcmp(name, names[i]))
      return i;
  return -1;
}

int im_quantizer_parse(const char *name) {
  if (!strcmp(name, "median"))
    return IM_QUANT_MEDIAN;
  if (!strcmp(name, "k-means"))
    return IM_QUANT_KMEANS;
  return find_name(name, im_quantizer_names, IM_QUANT_COUNT);
}

int im_dither_parse(const char *name) {
  if (!strcmp(name, "fs"))
    return IM_DITHER_FS;
  if (!strcmp(name, "jjn"))
    return IM_DITHER_JJN;
  if (!strcmp(name, "bayer") || !strcmp(name, "ordered"))
    return IM_DITHER_BAYER4;
  if (!strcmp(name, "sierra2"))
    return IM_DITHER_SIERRA2;
  return find_name(name, im_dither_names, IM_DITHER_COUNT);
}

int im_palette_from_rgba(im_palette *palette, const uint32_t *rgba, int count) {
  if (!palette || !rgba || count < 1)
    return -1;
  palette->count = count > 256 ? 256 : count;
  for (int i = 0; i < palette->count; i++) {
    int index = count > 256 ? (int)((int64_t)i * (count - 1) / 255) : i;
    uint32_t color = rgba[index];
    palette->rgb[i][0] = color >> 24;
    palette->rgb[i][1] = color >> 16;
    palette->rgb[i][2] = color >> 8;
  }
  return 0;
}

static int palette_list(const char *list, im_palette *p) {
  p->count = 0;
  for (;;) {
    size_t n = strcspn(list, "+");
    if (p->count == 256 || n != 6 + (size_t)(*list == '#'))
      return -1;
    char hex[8] = {0};
    uint32_t rgba;
    memcpy(hex, list, n);
    if (im_edit_color(hex, &rgba))
      return -1;
    uint8_t *rgb = p->rgb[p->count++];
    rgb[0] = rgba >> 24, rgb[1] = rgba >> 16, rgb[2] = rgba >> 8;
    if (!list[n])
      return 0;
    list += n + 1;
  }
}

int im_palette_named(const char *name, im_palette *p) {
  static const struct {
    const char *name, *colors;
  } presets[] = {
      {"gameboy", "0F380F+306230+8BAC0F+9BBC0F"},
      {"cga", "000000+55FFFF+FF55FF+FFFFFF"},
      {"ega", "000000+0000AA+00AA00+00AAAA+AA0000+AA00AA+AA5500+AAAAAA+"
              "555555+5555FF+55FF55+55FFFF+FF5555+FF55FF+FFFF55+FFFFFF"},
      {"pico8", "000000+1D2B53+7E2553+008751+AB5236+5F574F+C2C3C7+FFF1E8+"
                "FF004D+FFA300+FFEC27+00E436+29ADFF+83769C+FF77A8+FFCCAA"},
  };
  if (!name || !p)
    return -1;
  if (!strcmp(name, "mono"))
    name = "gray2";
  if (!strncmp(name, "gray", 4)) {
    int levels = 0;
    for (name += 4; *name; name++) {
      if (*name < '0' || *name > '9' || levels > 256)
        return -1;
      levels = levels * 10 + *name - '0';
    }
    if (levels < 2 || levels > 256)
      return -1;
    p->count = levels;
    for (int i = 0; i < levels; i++)
      memset(p->rgb[i], (255 * i + (levels - 1) / 2) / (levels - 1), 3);
    return 0;
  }
  if (!strcmp(name, "web")) {
    p->count = 216;
    for (int i = 0; i < p->count; i++) {
      p->rgb[i][0] = 51 * (i / 36);
      p->rgb[i][1] = 51 * (i / 6 % 6);
      p->rgb[i][2] = 51 * (i % 6);
    }
    return 0;
  }
  for (size_t i = 0; i < sizeof presets / sizeof *presets; i++)
    if (!strcmp(name, presets[i].name))
      return palette_list(presets[i].colors, p);
  return palette_list(name, p);
}
