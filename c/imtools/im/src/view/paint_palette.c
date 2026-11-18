#include "../../../common/settings_write.h"
#include "paint_palette.h"
#include "theme.h"
#include "../edit.h"
#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

static const uint32_t classic[] = {
    0x000000ffu, 0x545454ffu, 0xa0a0a0ffu, 0xffffffffu, 0xff3333ffu, 0xeb781cffu, 0xfbcc40ffu, 0x7cc45affu,
    0x369345ffu, 0x078a93ffu, 0x4cc9cdffu, 0x315cb3ffu, 0x719bedffu, 0x8a429effu, 0xd47ddbffu, 0x895f4bffu,
};
static const uint32_t ink[] = {
    0x16181fffu, 0x282d39ffu, 0x454e5bffu, 0x667587ffu, 0x8a9baaffu, 0xb2c1cbffu, 0xdce3e8ffu, 0xf8f9f4ffu,
};
static const uint32_t earth[] = {
    0x302225ffu, 0x663a35ffu, 0xa35b4affu, 0xe58d70ffu, 0x825530ffu, 0xc1874dffu, 0xf0c182ffu, 0xe9e0cbffu,
};
static const uint32_t pastel[] = {
    0xdf8fa9ffu, 0xf3b8c7ffu, 0xf8cb9effu, 0xfff0c9ffu, 0xb4dfb9ffu, 0xb6dde8ffu, 0xc7bce9ffu, 0xf1ebfcffu,
};
static const uint32_t ocean[] = {
    0x111e36ffu, 0x203c61ffu, 0x205d82ffu, 0x2e94a5ffu, 0x3aaca3ffu, 0x78c9c1ffu, 0xb3ddd5ffu, 0xe5f1edffu,
};
static const uint32_t arcade[] = {
    0xfe365fffu, 0xfe812fffu, 0xffdc41ffu, 0x7ee94dffu, 0x24dbd0ffu, 0x369bffffu, 0x9c69ffffu, 0xf265d5ffu,
};
static const uint32_t forest[] = {
    0x23322affu, 0x34483affu, 0x476249ffu, 0x5f7f52ffu, 0x8da267ffu, 0xb2bd80ffu, 0xcfd49bffu, 0xe7e5beffu,
};
static const uint32_t sunset[] = {
    0x302342ffu, 0x573460ffu, 0x8b476fffu, 0xc2607cffu, 0xe57a82ffu, 0xf6947cffu, 0xfbc284ffu, 0xfde6aeffu,
};

#define PALETTE(label, colors) {label, colors, sizeof colors / sizeof *colors}
static const ViewPalette builtins[] = {
    {"System", NULL, 0},       PALETTE("Classic", classic), PALETTE("Ink", ink),
    PALETTE("Earth", earth),   PALETTE("Pastel", pastel),   PALETTE("Ocean", ocean),
    PALETTE("Arcade", arcade), PALETTE("Forest", forest),   PALETTE("Sunset", sunset),
};
#undef PALETTE

enum { BUILTIN_COUNT = sizeof builtins / sizeof *builtins, NAME_LIMIT = 32 };
typedef struct {
  ViewPalette *items;
  int count, capacity, failed;
  long next_name;
} Palettes;
typedef struct {
  uint32_t *colors;
  int count, capacity, failed;
} Favorites;
static uint64_t palette_revision;
uint64_t view_palette_revision(void) { return palette_revision; }
static Palettes custom;
static Favorites favorites;
static char default_name[NAME_LIMIT + 16];
static const char custom_prefix[] = "im.palette.", favorite_prefix[] = "im.favorite.";

static void free_palettes(Palettes *p) {
  for (int i = 0; i < p->count; i++) {
    free((void *)p->items[i].name);
    free((void *)p->items[i].colors);
  }
  free(p->items);
  *p = (Palettes){0};
}
static void cleanup(void) {
  free_palettes(&custom);
  free(favorites.colors);
  favorites = (Favorites){0};
}
static void register_cleanup(void) {
  static int registered;
  if (!registered)
    registered = atexit(cleanup) == 0;
}
static void *grow(void *items, int *capacity, size_t size) {
  int next = *capacity > INT_MAX / 2 ? INT_MAX : *capacity ? *capacity * 2 : 8;
  if (next <= *capacity || (size_t)next > SIZE_MAX / size)
    return NULL;
  void *p = realloc(items, (size_t)next * size);
  if (p)
    *capacity = next;
  return p;
}
static int custom_index(const Palettes *p, const char *name) {
  for (int i = 0; i < p->count; i++)
    if (!strcmp(p->items[i].name, name))
      return i;
  return -1;
}
static int color_index(const ViewPalette *palette, uint32_t color) {
  for (int i = 0; i < palette->count; i++)
    if (palette->colors[i] == color)
      return i;
  return -1;
}
static int is_custom(int index) { return index >= BUILTIN_COUNT && index < BUILTIN_COUNT + custom.count; }
int view_palette_count(void) { return BUILTIN_COUNT + custom.count + (favorites.count > 0); }

const ViewPalette *view_palette_at(int index) {
  if (index < 0 || index >= view_palette_count())
    return NULL;
  if (is_custom(index))
    return &custom.items[index - BUILTIN_COUNT];
  if (index >= BUILTIN_COUNT) {
    static ViewPalette starred;
    starred = (ViewPalette){custom_index(&custom, "Favorites") < 0 ? "Favorites" : "Favorites (starred)",
                            favorites.colors, favorites.count};
    return &starred;
  }
  static ViewPalette stock[BUILTIN_COUNT];
  static char label[BUILTIN_COUNT][NAME_LIMIT + 16];
  stock[index] = builtins[index];
  if (!index) {
    stock[index].colors = view_theme_swatches();
    stock[index].count = view_theme_swatch_count();
  }
  if (custom_index(&custom, builtins[index].name) >= 0) {
    snprintf(label[index], sizeof label[index], "%s (built-in)", builtins[index].name);
    stock[index].name = label[index];
  }
  return &stock[index];
}
static int find_index(const char *name) {
  if (!name)
    return -1;
  int i = custom_index(&custom, name);
  if (i >= 0)
    return BUILTIN_COUNT + i;
  for (i = 0; i < BUILTIN_COUNT; i++)
    if (!strcasecmp(builtins[i].name, name) || !strcmp(view_palette_at(i)->name, name))
      return i;
  if (favorites.count &&
      (!strcasecmp("Favorites", name) || !strcmp(view_palette_at(BUILTIN_COUNT + custom.count)->name, name)))
    return BUILTIN_COUNT + custom.count;
  return -1;
}
const ViewPalette *view_palette_find(const char *name) { return view_palette_at(find_index(name)); }
int view_palette_default(void) {
  int index = find_index(default_name);
  return index >= 0 ? index : 0;
}

static int favorite_position(const Favorites *f, uint32_t color) {
  int lo = 0, hi = f->count;
  while (lo < hi) {
    int mid = lo + (hi - lo) / 2;
    if (f->colors[mid] < color)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}
static void update_favorite(Favorites *f, uint32_t color, int add) {
  int i = favorite_position(f, color);
  if (f->failed || (i < f->count && f->colors[i] == color) == add)
    return;
  if (add) {
    if (f->count == f->capacity) {
      uint32_t *colors = grow(f->colors, &f->capacity, sizeof *colors);
      if (!colors) {
        f->failed = 1;
        return;
      }
      f->colors = colors;
    }
    memmove(f->colors + i + 1, f->colors + i, (size_t)(f->count - i) * sizeof color);
    f->colors[i] = color;
    f->count++;
  } else {
    f->count--;
    memmove(f->colors + i, f->colors + i + 1, (size_t)(f->count - i) * sizeof color);
  }
}
static void read_favorite(const char *key, const char *value, void *context) {
  if (strncmp(key, favorite_prefix, sizeof favorite_prefix - 1))
    return;
  const char *hex = key + sizeof favorite_prefix - 1;
  uint32_t color;
  if (strlen(hex) == 8 && strspn(hex, "0123456789ABCDEF") == 8 && (!strcmp(value, "0") || !strcmp(value, "1")) &&
      !im_edit_color(hex, &color))
    update_favorite(context, color, *value == '1');
}
static const char *prepare_favorite(const char *path, const char **key, const char **value, void *ctx) {
  Favorites *f = ctx;
  if (!imtools_config_read(path, read_favorite, f))
    return "Could not read favorites";
  read_favorite(*key, *value, f);
  return f->failed ? "Not enough memory for favorites" : NULL;
}
int view_palette_is_favorite(uint32_t color) {
  int i = favorite_position(&favorites, color);
  return i < favorites.count && favorites.colors[i] == color;
}
int view_palette_favorite(uint32_t color, int add, int *index, char *status, size_t cap) {
  char path[4096], key[sizeof favorite_prefix + 8];
  Favorites next = {0};
  snprintf(key, sizeof key, "%s%08" PRIX32, favorite_prefix, color);
  const char *error = imtools_config_path(path, sizeof path)
                          ? imtools_update_setting(path, key, add ? "1" : "0", prepare_favorite, &next)
                          : "Cannot locate settings";
  if (error) {
    free(next.colors);
    snprintf(status, cap, "%s", error);
    return 0;
  }
  register_cleanup();
  free(favorites.colors);
  favorites = next;
  palette_revision++;
  *index = favorites.count ? BUILTIN_COUNT + custom.count : view_palette_default();
  snprintf(status, cap, "%s Favorites", add ? "Added to" : "Removed from");
  return 1;
}

static ViewPalette *put_palette(Palettes *p, const char *name) {
  int pos = custom_index(p, name);
  if (pos >= 0)
    return &p->items[pos];
  if (p->count >= INT_MAX - BUILTIN_COUNT - 1)
    return NULL;
  if (p->count == p->capacity) {
    ViewPalette *items = grow(p->items, &p->capacity, sizeof *items);
    if (!items)
      return NULL;
    p->items = items;
  }
  char *label = malloc(strlen(name) + 1);
  if (!label)
    return NULL;
  strcpy(label, name);
  p->items[p->count] = (ViewPalette){.name = label};
  return &p->items[p->count++];
}
static void read_custom(const char *key, const char *value, void *context) {
  Palettes *p = context;
  if (p->failed || strncmp(key, custom_prefix, sizeof custom_prefix - 1))
    return;
  const char *name = key + sizeof custom_prefix - 1;
  if (!*name || strlen(name) > NAME_LIMIT || isspace((unsigned char)*name))
    return;
  for (int i = 1; i <= 4; i++)
    if (!strcmp(builtins[i].name, name))
      return;
  if (!strcasecmp(name, "My Palette") && !p->next_name)
    p->next_name = 2;
  if (!strncasecmp(name, "My Palette ", 11) && isdigit((unsigned char)name[11])) {
    char *end;
    errno = 0;
    long number = strtol(name + 11, &end, 10);
    if (!*end && !errno && number >= p->next_name && number < LONG_MAX)
      p->next_name = number + 1;
  }
  uint32_t *colors = NULL;
  int capacity = 0, count = 0;
  while (*value) {
    while (isspace((unsigned char)*value))
      value++;
    size_t n = strcspn(value, ", \t\r\n");
    char token[10];
    uint32_t rgba;
    if (!n || n >= sizeof token)
      goto discard;
    memcpy(token, value, n);
    token[n] = 0;
    if (im_edit_color(token, &rgba))
      goto discard;
    if (count == capacity) {
      uint32_t *next = grow(colors, &capacity, sizeof *colors);
      if (!next) {
        p->failed = 1;
        goto discard;
      }
      colors = next;
    }
    colors[count++] = rgba;
    value += n;
    while (isspace((unsigned char)*value))
      value++;
    if (!*value)
      break;
    if (*value++ != ',' || !*value)
      goto discard;
  }
  ViewPalette *item = put_palette(p, name);
  if (item) {
    free((void *)item->colors);
    item->colors = colors;
    item->count = count;
    return;
  }
  p->failed = 1;
discard:
  free(colors);
}

void view_palette_config(const char *key, const char *value) {
  if (!strcmp(key, "im.palette")) {
    if (strlen(value) < sizeof default_name)
      strcpy(default_name, value);
  } else if (!strncmp(key, custom_prefix, sizeof custom_prefix - 1)) {
    register_cleanup();
    read_custom(key, value, &custom);
    palette_revision++;
  } else if (!strncmp(key, favorite_prefix, sizeof favorite_prefix - 1)) {
    register_cleanup();
    read_favorite(key, value, &favorites);
    palette_revision++;
  }
}

enum swatch_edit { NEW_PALETTE, INSERT_COLOR, REPLACE_COLOR, DELETE_COLOR, MOVE_COLOR };
typedef struct {
  Palettes next;
  const ViewPalette *source;
  int custom, from, to, index, refresh;
  enum swatch_edit edit;
  uint32_t color;
  char key[sizeof custom_prefix + NAME_LIMIT];
  char *encoded;
} PaletteChange;

static const char *prepare_palette(const char *path, const char **key, const char **value, void *ctx) {
  PaletteChange *c = ctx;
  if (!imtools_config_read(path, read_custom, &c->next) || c->next.failed)
    return "Could not read palettes";
  const ViewPalette *base = c->source;
  ViewPalette *item;
  if (c->edit != NEW_PALETTE && c->custom) {
    int idx = custom_index(&c->next, base->name);
    c->index = idx;
    if (idx < 0) {
      c->refresh = 1;
      return "Palette no longer exists";
    }
    item = &c->next.items[idx];
    if ((c->edit != INSERT_COLOR || c->to >= 0) &&
        (item->count != base->count ||
         (base->count && memcmp(item->colors, base->colors, (size_t)base->count * sizeof *base->colors)))) {
      c->refresh = 1;
      return "Palette changed in another window";
    }
    base = item;
  } else {
    char name[NAME_LIMIT + 1] = "My Palette";
    if (c->next.next_name > 1)
      snprintf(name, sizeof name, "My Palette %ld", c->next.next_name);
    if (custom_index(&c->next, name) >= 0)
      return "No automatic palette name available";
    item = put_palette(&c->next, name);
    if (!item)
      return "Not enough memory for a palette";
  }
  int count = c->edit == NEW_PALETTE ? 0 : base->count;
  int from = c->from, to = c->to < 0 ? count : c->to;
  if (c->edit == DELETE_COLOR || c->edit == MOVE_COLOR || c->edit == REPLACE_COLOR) {
    if (from < 0 || from >= count || (c->edit == MOVE_COLOR && (to < 0 || to >= count)))
      return "Swatch no longer exists";
  } else if (to > count || count == INT_MAX)
    return "Cannot insert swatch";
  int size = count + (c->edit == DELETE_COLOR ? -1 : c->edit == NEW_PALETTE || c->edit == INSERT_COLOR);
  if ((size_t)size > (SIZE_MAX - 1) / 10)
    return "Palette is too large";
  uint32_t *colors = size ? malloc((size_t)size * sizeof *colors) : NULL;
  c->encoded = malloc((size_t)size * 10 + 1);
  if ((size && !colors) || !c->encoded) {
    free(colors);
    return "Not enough memory for a palette";
  }
  int src = 0;
  char *out = c->encoded;
  for (int i = 0; i < size; i++) {
    if ((c->edit == MOVE_COLOR || c->edit == DELETE_COLOR || c->edit == REPLACE_COLOR) && src == from)
      src++;
    if (c->edit != DELETE_COLOR && i == to)
      colors[i] = c->edit == MOVE_COLOR ? base->colors[from] : c->color;
    else
      colors[i] = base->colors[src++];
    static const char hex[] = "0123456789ABCDEF";
    if (i)
      *out++ = ',';
    *out++ = '#';
    for (int shift = 28; shift >= 0; shift -= 4)
      *out++ = hex[(colors[i] >> shift) & 15];
  }
  *out = 0;
  free((void *)item->colors);
  item->colors = colors;
  item->count = size;
  c->index = (int)(item - c->next.items);
  snprintf(c->key, sizeof c->key, "%s%s", custom_prefix, item->name);
  *key = c->key;
  *value = c->encoded;
  return NULL;
}
static int change_palette(int *index, enum swatch_edit edit, int from, int to, uint32_t color, char *status,
                          size_t cap) {
  char path[4096];
  PaletteChange change = {.edit = edit,
                          .custom = is_custom(*index),
                          .source = view_palette_at(*index),
                          .from = from,
                          .to = to,
                          .color = color};
  const char *error = change.source && imtools_config_path(path, sizeof path)
                          ? imtools_update_setting(path, NULL, NULL, prepare_palette, &change)
                          : "Cannot locate palette settings";
  free(change.encoded);
  if (error && !change.refresh) {
    snprintf(status, cap, "%s", error);
    free_palettes(&change.next);
    return 0;
  }
  register_cleanup();
  free_palettes(&custom);
  custom = change.next;
  palette_revision++;
  *index = change.index < 0 ? view_palette_default() : BUILTIN_COUNT + change.index;
  snprintf(status, cap, "%s", error ? error : custom.items[change.index].name);
  return !error;
}
int view_palette_insert(int *palette, int index, uint32_t rgba, char *status, size_t cap) {
  return change_palette(palette, INSERT_COLOR, -1, index, rgba, status, cap);
}
int view_palette_replace(int *palette, int index, uint32_t rgba, char *status, size_t cap) {
  return change_palette(palette, REPLACE_COLOR, index, index, rgba, status, cap);
}
int view_palette_delete(int *palette, int index, char *status, size_t cap) {
  return change_palette(palette, DELETE_COLOR, index, -1, 0, status, cap);
}
int view_palette_move(int *palette, int from, int to, char *status, size_t cap) {
  return change_palette(palette, MOVE_COLOR, from, to, 0, status, cap);
}
int view_palette_edit_enabled(ViewPaletteEdit edit, int index, uint32_t color) {
  if (edit == VIEW_PALETTE_CREATE)
    return 1;
  const ViewPalette *p = view_palette_at(index);
  if (!p)
    return 0;
  int pos = color_index(p, color);
  return edit == VIEW_PALETTE_ADD ? pos < 0 : pos >= 0;
}
int view_palette_edit(ViewPaletteEdit edit, int *index, uint32_t color, char *status, size_t cap) {
  if (edit == VIEW_PALETTE_CREATE)
    return change_palette(index, NEW_PALETTE, -1, -1, color, status, cap);
  if (edit == VIEW_PALETTE_ADD)
    return view_palette_insert(index, -1, color, status, cap);
  const ViewPalette *p = view_palette_at(*index);
  return p && view_palette_delete(index, color_index(p, color), status, cap);
}
