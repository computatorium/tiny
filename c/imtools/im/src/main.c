#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#include <CoreFoundation/CoreFoundation.h>
#include <sys/mount.h>
#endif
#include "../../common/settings_write.h"
#include "../../common/terminal.h"
#include "im.h"
#include "edit.h"
#include "palette.h"
#include "view/color_menu.h"
#include "view/paint_palette.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <wchar.h>
#include <windows.h>
#define mkdir(p, m) _mkdir(p)
int _dowildcard = -1; // MinGW expands filename wildcards before main.
#else
#include <unistd.h>
#endif

#include "help_topics.h"

typedef struct {
  char k;
  int a, b, c, d;
  double f;
  uint32_t color;
  int size;
  int brush;
  im_blur_method blur_method;
  uint32_t seed;
  im_palette palette;
} op;

typedef struct {
  int columns, cell_w, cell_h, gap;
  uint32_t background;
} sheet_options;

static op ops[64];
static int nops, verbose, inplace, color_out, color_err, ofmt = -1;
static const char *odir, *ofile, *oext;
static wopt opt = {-1, 0, -1};
static char **ins;
static atomic_int failures;

static void config_setting(const char *key, const char *value, void *context) {
  (void)context;
  view_config_setting(key, value);
  if (!strcmp(key, "im.quality"))
    opt.q = imtools_config_int(value, 0, 100, opt.q);
  else if (!strcmp(key, "im.threads"))
    im_threads = imtools_config_int(value, 1, 64, im_threads);
}

static void usage(void) {
  printf("%susage: im [options] [operations] FILE... [target]%s\n", color_out ? "\033[1;36m" : "",
         color_out ? "\033[0m" : "");
  puts("       im i FILE...     show details (im FILE shows size and format)\n"
       "       im v FILE|DIR... open the viewer\n"
       "       im tui FILE|DIR... browse interactively in the terminal\n"
       "       im t FILE...     print inline terminal images\n"
       "       im d A B         compare pixels\n"
       "       im sheet -o OUTPUT FILE...   make a contact sheet\n"
       "       im formats --read | --write   list supported input or output formats\n"
       "       im config [init]  print the settings path or initialize the file\n"
       "       im help [TOPIC]   show help");
}

static char command_verb(const char *s) {
  if (!strcmp(s, "i") || !strcmp(s, "info"))
    return 'i';
  if (!strcmp(s, "v") || !strcmp(s, "view"))
    return 'v';
  if (!strcmp(s, "tui"))
    return 'T';
  if (!strcmp(s, "t"))
    return 't';
  if (!strcmp(s, "d") || !strcmp(s, "diff"))
    return 'd';
  if (!strcmp(s, "sheet"))
    return 's';
  return 0;
}

static int integer(const char **s, int *v) {
  char *end;
  errno = 0;
  long n = strtol(*s, &end, 10);
  if (end == *s || errno || n < INT_MIN || n > INT_MAX)
    return 0;
  *s = end, *v = (int)n;
  return 1;
}
static int geom(const char *s, int *w, int *h, const char **end) {
  *w = *h = 0;
  if (isdigit((unsigned char)*s) && !integer(&s, w))
    return 0;
  if (*s++ != 'x')
    return 0;
  if (isdigit((unsigned char)*s) && !integer(&s, h))
    return 0;
  *end = s;
  return *w > 0 || *h > 0;
}
static int number(const char *s, double *v) {
  char *e;
  *v = strtod(s, &e);
  return *s && e != s && !*e && isfinite(*v);
}

static void split_fields(char *s, char **fields, size_t count) {
  for (size_t i = 0; i < count; i++) {
    fields[i] = s;
    if (s && i + 1 < count) {
      char *comma = strchr(s, ',');
      if (comma)
        *comma++ = '\0';
      s = comma;
    }
  }
}

static int bounded_integer(const char *s, int *value, int min, int max) {
  return integer(&s, value) && !*s && *value >= min && *value <= max;
}

static int named_palette(const char *name, im_palette *palette) {
  if (!im_palette_named(name, palette))
    return 1;
  const ViewPalette *view = view_palette_find(name);
  return view && !im_palette_from_rgba(palette, view->colors, view->count);
}

static const char *parse_palette_op(const char *s, op *o, const char **error) {
  int quantize = !strncmp(s, "quantize:", 9);
  if (!quantize && strncmp(s, "dither:", 7))
    return NULL;
  char *args = strdup(s + (quantize ? 9 : 7));
  if (!args) {
    *error = "out of memory";
    return NULL;
  }
  char *fields[4];
  split_fields(args, fields, quantize ? 4 : 3);
  *o = (op){.k = quantize ? 'Q' : 'I', .b = IM_QUANT_MEDIAN, .c = IM_DITHER_NONE, .d = 100};
  if (quantize) {
    if (!bounded_integer(fields[0], &o->a, 1, 256))
      *error = "color count must be an integer in 1..256";
    else if (fields[1] && (o->b = im_quantizer_parse(fields[1])) < 0)
      *error = "unknown quantizer (im help quantize)";
    else if (fields[2] && (o->c = im_dither_parse(fields[2])) < 0)
      *error = "unknown dither method (im help dither)";
    else if (fields[3] && !bounded_integer(fields[3], &o->d, 0, 100))
      *error = "dither strength must be an integer in 0..100";
  } else {
    if ((o->c = im_dither_parse(fields[0])) < 0)
      *error = "unknown dither method (im help dither)";
    else if (!named_palette(fields[1] ? fields[1] : "mono", &o->palette))
      *error = "unknown or invalid palette (im help dither)";
    else if (fields[2] && !bounded_integer(fields[2], &o->d, 0, 100))
      *error = "dither strength must be an integer in 0..100";
  }
  free(args);
  return *error ? NULL : quantize ? "quantize" : "dither";
}

static int parse_stroke(const char *s, op *o) {
  if (*s++ != ',' || !integer(&s, &o->size) || o->size < IMTOOLS_BRUSH_SIZE_MIN || o->size > IMTOOLS_BRUSH_SIZE_MAX ||
      *s++ != ',')
    return 0;
  o->brush = -1;
  if (!strchr(s, ','))
    return !im_edit_color(s, &o->color);
  char *args = strdup(s);
  if (!args)
    return 0;
  char *fields[3];
  split_fields(args, fields, 3);
  int valid = !im_edit_color(fields[0], &o->color) && (o->brush = im_brush_parse(fields[1])) >= 0;
  if (valid && fields[2]) {
    char *end;
    errno = 0;
    unsigned long seed = strtoul(fields[2], &end, 10);
    valid = isdigit((unsigned char)fields[2][0]) && !*end && !errno && seed <= UINT32_MAX;
    o->seed = (uint32_t)seed;
  }
  free(args);
  return valid;
}

// Rectangle arguments give a position and size, while brush endpoints refer to pixel centers.
static const char *parse_edit(const char *s, op *o) {
  const char *name;
  if (!strncmp(s, "blur:", 5))
    name = "blur", s += 5;
  else if (!strncmp(s, "redact:", 7))
    name = "redact", s += 7;
  else if (!strncmp(s, "stroke:", 7))
    name = "stroke", s += 7;
  else
    return NULL;
  *o = (op){0};
  if (!integer(&s, &o->a) || *s++ != ',' || !integer(&s, &o->b) || *s++ != ',' || !integer(&s, &o->c) || *s++ != ',' ||
      !integer(&s, &o->d))
    return NULL;
  if (*name == 's') {
    o->k = 'D';
    if (!parse_stroke(s, o))
      return NULL;
  } else {
    if (o->c < 1 || o->d < 1)
      return NULL;
    if (*name == 'b') {
      o->k = 'B';
      o->size = view_blur_radius();
      o->blur_method = view_blur_method();
      if (*s && (*s++ != ',' || !integer(&s, &o->size) || o->size < IMTOOLS_BLUR_RADIUS_MIN ||
                 o->size > IMTOOLS_BLUR_RADIUS_MAX))
        return NULL;
      if (*s) {
        int method = *s++ == ',' ? im_blur_parse(s) : -1;
        if (method < 0)
          return NULL;
        o->blur_method = (im_blur_method)method;
      }
    } else {
      o->k = 'X';
      o->color = view_redact_color();
      if (*s && (*s++ != ',' || im_edit_color(s, &o->color)))
        return NULL;
    }
  }
  return name;
}
static const char *parse_op(const char *s, op *o, wopt *encoding, const char **error) {
  const char *e;
  double v;
  int w, h, x, y, n = -1;
  const char *edit = parse_edit(s, o);
  if (edit)
    return edit;
  if (!strncmp(s, "blur:", 5)) {
    *error = "expected X,Y,W,H[,RADIUS[,METHOD]] with box, gaussian, motion, or surface (im help blur)";
    return NULL;
  }
  if (!strncmp(s, "stroke:", 7)) {
    *error = "expected X0,Y0,X1,Y1,SIZE,COLOR[,BRUSH[,SEED]] (im help stroke)";
    return NULL;
  }
  const char *palette = parse_palette_op(s, o, error);
  if (palette || *error)
    return palette;
#define PIXELS(name, kind, aa, bb, cc, dd, factor)                                                                     \
  (*o = (op){.k = kind, .a = aa, .b = bb, .c = cc, .d = dd, .f = factor}, (name))
  if (geom(s, &w, &h, &e) && (!*e || ((*e == '!' || *e == '^') && !e[1]))) {
    int mode = w && h ? (*e == '!' ? 1 : *e == '^' ? 2 : 0) : 0;
    return PIXELS(mode == 2 ? "fill" : mode == 1 ? "exact" : "fit", 'S', w, h, mode, 0, 0);
  }
  if (strchr(s, '%') && s[strlen(s) - 1] == '%' && sscanf(s, "%lf%%%n", &v, &n) == 1 && n > 0 && !s[n] && isfinite(v) &&
      v > 0)
    return PIXELS("scale", 'P', 0, 0, 0, 0, v);
  if (*s == 'c' && geom(s + 1, &w, &h, &e) && w > 0 && h > 0) {
    if (!*e)
      return PIXELS("crop", 'C', w, h, 0, 0, 1);
    if (*e++ == '+' && integer(&e, &x) && *e++ == '+' && integer(&e, &y) && !*e)
      return PIXELS("crop", 'C', w, h, x, y, 0);
  }
  if (*s == 'r' && number(s + 1, &v) && fmod(v, 90) == 0)
    return PIXELS("rotate", 'R', (int)fmod(v, 360), 0, 0, 0, 0);
  if (!strcmp(s, "fh") || !strcmp(s, "fv"))
    return PIXELS("flip", 'F', s[1] == 'v', 0, 0, 0, 0);
  if (!strcmp(s, "bw"))
    return PIXELS("grayscale", 'G', 0, 0, 0, 0, 0);
  if ((*s == 'b' || *s == 'k') && number(s + 1, &v))
    return PIXELS(*s == 'b' ? "brightness" : "contrast", *s, 0, 0, 0, 0, v);
  if (*s == 'g' && number(s + 1, &v) && v > 0)
    return PIXELS("gamma", 'g', 0, 0, 0, 0, v);
#undef PIXELS
  o->k = '-';
  if (*s == 'q' && number(s + 1, &v) && v >= 0 && v <= 100) {
    encoding->q = (int)v;
    return "quality";
  }
  if (*s == 'e' && isdigit((unsigned char)s[1]) && !s[2]) {
    encoding->effort = s[1] - '0';
    return "effort";
  }
  if (!strcmp(s, "ll")) {
    encoding->lossless = 1;
    return "lossless";
  }
  return NULL;
}

static int long_option(const char *s, const char *name) {
  size_t n = strlen(name);
  return !strncmp(s, name, n) && (s[n] == '=' || !s[n]);
}

static const char *option_value(int argc, char **argv, int *i) {
  const char *s = argv[*i], *equal = strchr(s, '=');
  if (s[1] == 'j' && s[2])
    return s + 2;
  if (equal)
    return equal + 1;
  return *i + 1 < argc ? argv[++*i] : NULL;
}

static int help_for(const char *topic) {
  if (!strncmp(topic, "dither:", 7))
    return im_help_topic("dither");
  if (!strncmp(topic, "quantize:", 9))
    return im_help_topic("quantize");
  op parsed;
  wopt ignored;
  const char *error = NULL;
  const char *name = parse_op(topic, &parsed, &ignored, &error);
  if (name)
    return im_help_topic(name);
  if (!strncmp(topic, "-j", 2) && topic[2])
    topic = "-j";
  else if (strchr(topic, '=')) {
    static const char *const flags[] = {"--threads", "--output", "--quality", "--effort",
                                        "--columns", "--cell",   "--gap",     "--background"};
    for (size_t i = 0; i < sizeof flags / sizeof *flags; i++)
      if (long_option(topic, flags[i]))
        return im_help_topic(flags[i]);
  }
  return im_help_topic(topic);
}

static int show_help(int argc, char **argv) {
  if (argc == 2) {
    if (help_flag(argv[1]))
      usage();
    else
      puts("Use im help TOPIC for syntax and examples. List all topics with im help topics.\n"
           "  Commands     convert, info (i), view (v), terminal (t), tui, diff (d), sheet\n"
           "  Conversion   operations, quality, effort, lossless, output, batch, streams\n"
           "  Reference    formats, options, config, desktop, environment, controls, metadata, examples\n"
           "Try im help quantize, im help dither, im v --help or im help webp.");
    return 0;
  }
  if (argc != 3) {
    fputs("usage: im help [TOPIC]\n", stderr);
    return 2;
  }
  if (help_for(argv[2]))
    return 0;
  fputs("im: unknown help topic '", stderr);
  im_terminal_path(stderr, argv[2]);
  fputs("' (im help topics)\n", stderr);
  return 2;
}

static int apply(img *im, const op *o) {
  if (o->k == 'S' || o->k == 'P') {
    double sx = o->k == 'P' ? o->f / 100 : o->a ? (double)o->a / im->w : (double)o->b / im->h;
    double sy = o->k == 'P' ? sx : o->b ? (double)o->b / im->h : sx;
    if (o->k == 'S' && !o->a)
      sx = sy;
    if (o->k == 'S' && o->c != 1)
      sx = sy = o->c == 2 ? fmax(sx, sy) : fmin(sx, sy);
    double dw = im->w * sx, dh = im->h * sy;
    if (o->c == 2 && o->a && o->b) {
      if (!img_size_ok(o->a, o->b))
        return -1;
      int64_t w = llround(dw), h = llround(dh);
      return im_resize_region(im, w, h, (w - o->a) / 2, (h - o->b) / 2, o->a, o->b);
    }
    if (!isfinite(dw) || !isfinite(dh) || dw > INT_MAX / 16 || dh > INT_MAX / 16)
      return -1;
    int w = (int)lround(dw), h = (int)lround(dh);
    return im_resize(im, w < 1 ? 1 : w, h < 1 ? 1 : h);
  }
  if ((o->k == 'X' || o->k == 'B') &&
      (o->a >= im->w || o->b >= im->h || (int64_t)o->a + o->c <= 0 || (int64_t)o->b + o->d <= 0)) {
    fputs("im: edit rectangle does not intersect the image\n", stderr);
    return -1;
  }
  switch (o->k) {
  case 'Q': {
    im_palette palette;
    if (im_palette_build(im, &palette, o->a, o->b) < 0)
      return -1;
    return im_palette_apply(im, &palette, o->c, o->d);
  }
  case 'I':
    return im_palette_apply(im, &o->palette, o->c, o->d);
  case 'B':
    return im_edit_blur_method(im, o->a, o->b, o->c, o->d, o->size, o->blur_method) < 0 ? -1 : 0;
  case 'X':
    return im_edit_redact(im, o->a, o->b, o->c, o->d, o->color) < 0 ? -1 : 0;
  case 'D':
    if (o->brush == IM_BRUSH_BLUR)
      return im_edit_blur_stroke(im, o->a + .5, o->b + .5, o->c + .5, o->d + .5, o->size, (uint8_t)o->color,
                                 view_blur_radius(), view_blur_method()) < 0
                 ? -1
                 : 0;
    if (o->brush == IM_BRUSH_DITHER) {
      uint8_t opacity = (uint8_t)o->color;
      if (!opacity)
        return 0;
      int x = o->a < 0 ? 0 : o->a >= im->w ? im->w - 1 : o->a;
      int y = o->b < 0 ? 0 : o->b >= im->h ? im->h - 1 : o->b;
      ColorMenuOptions options;
      const char *error = color_menu_brush(&options, view_palette_at(view_palette_default()), im, x, y);
      if (error) {
        fprintf(stderr, "im: %s\n", error);
        return -1;
      }
      return im_edit_dither(im, o->a + .5, o->b + .5, o->c + .5, o->d + .5, o->size, opacity, &options.palette,
                            options.method, options.strength) < 0
                 ? -1
                 : 0;
    }
    if (o->brush >= 0)
      return im_edit_brush(im, o->a + .5, o->b + .5, o->c + .5, o->d + .5, o->brush, o->size, o->color, o->seed) < 0
                 ? -1
                 : 0;
    return im_edit_stroke(im, o->a + .5, o->b + .5, o->c + .5, o->d + .5, o->size, o->color) < 0 ? -1 : 0;
  case 'C':
    return o->f ? im_crop(im, (im->w - o->a) / 2, (im->h - o->b) / 2, o->a, o->b) : im_crop(im, o->c, o->d, o->a, o->b);
  case 'R':
    return im_rotate(im, o->a);
  case 'F':
    im_flip(im, o->a);
    break;
  case 'G':
    im_gray(im);
    break;
  case 'b':
    im_adjust(im, o->f, 0, 1);
    break;
  case 'k':
    im_adjust(im, 0, o->f, 1);
    break;
  case 'g':
    im_adjust(im, 0, 0, o->f);
    break;
  }
  return 0;
}

static int write_file(const char *path, const buf *b) {
  if (!strcmp(path, "-")) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    return fwrite(b->p, 1, b->n, stdout) == b->n && !fflush(stdout) ? 0 : -1;
  }
  struct stat st;
#ifdef _WIN32
  DWORD attr = GetFileAttributesA(path);
  if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
    errno = EINVAL;
    return -1;
  }
  int exists = !stat(path, &st);
#else
  int exists = !lstat(path, &st);
#endif
  if ((!exists && errno != ENOENT) || (exists && !S_ISREG(st.st_mode))) {
    errno = EINVAL;
    return -1;
  }
  char tmp[4128];
  int parent_len = (int)(im_basename(path) - path);
#ifdef _WIN32
  if (!parent_len && isalpha((unsigned char)path[0]) && path[1] == ':')
    parent_len = 2;
  int len = snprintf(tmp, sizeof tmp, "%.*s.im-%lx-XXXXXX", parent_len, path, (unsigned long)GetCurrentThreadId());
#else
  int len = snprintf(tmp, sizeof tmp, "%.*s.im-XXXXXX", parent_len, path);
#endif
  if (len < 0 || (size_t)len >= sizeof tmp) {
    errno = ENAMETOOLONG;
    return -1;
  }
#ifdef _WIN32
  if (_mktemp_s(tmp, strlen(tmp) + 1))
    return -1;
  FILE *f = fopen(tmp, "wbx");
#else
  int fd = mkstemp(tmp);
  if (fd < 0)
    return -1;
  if (fchmod(fd, exists ? st.st_mode & 0777 : im_create_mode)) {
    int e = errno;
    close(fd);
    remove(tmp);
    errno = e;
    return -1;
  }
  FILE *f = fdopen(fd, "wb");
  if (!f) {
    close(fd);
    remove(tmp);
    return -1;
  }
#endif
  if (!f)
    return -1;
  int ok = fwrite(b->p, 1, b->n, f) == b->n;
  if (fclose(f))
    ok = 0;
#ifdef _WIN32
  if (ok)
    ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
  if (ok)
    ok = rename(tmp, path) == 0;
#endif
  if (!ok) {
    int e = errno;
    remove(tmp);
    errno = e ? e : EIO;
  }
  return ok ? 0 : -1;
}
static double now_ms(void) {
  struct timespec t;
  timespec_get(&t, TIME_UTC);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static int is_dir(const char *p) {
  struct stat st;
  return !stat(p, &st) && S_ISDIR(st.st_mode);
}

static int out_path(const char *in, char *dst, size_t cap) {
  if (ofile)
    return snprintf(dst, cap, "%s", ofile) < (int)cap ? 0 : -1;
  const char *base = im_basename(in);
  const char *dot = strrchr(base, '.');
  int stem = dot && dot != base ? (int)(dot - base) : (int)strlen(base);
  const char *ext = oext ? oext + 1 : dot && dot != base ? dot + 1 : fmt_names[ofmt < 0 ? PNG : ofmt];
  int n = odir ? snprintf(dst, cap, "%s%s%.*s.%s", odir, im_path_separator(odir[strlen(odir) - 1]) ? "" : "/", stem,
                          base, ext)
               : snprintf(dst, cap, "%.*s%.*s.%s", (int)(base - in), in, stem, base, ext);
  return n >= 0 && (size_t)n < cap ? 0 : -1;
}
typedef struct {
  uint64_t device, inode;
  int valid;
} fileid;
static fileid file_id(const char *path) {
  fileid id = {0};
#ifdef _WIN32
  HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  BY_HANDLE_FILE_INFORMATION st;
  if (h != INVALID_HANDLE_VALUE) {
    if (GetFileInformationByHandle(h, &st))
      id = (fileid){st.dwVolumeSerialNumber, (uint64_t)st.nFileIndexHigh << 32 | st.nFileIndexLow, 1};
    CloseHandle(h);
  }
#else
  struct stat st;
  if (!stat(path, &st))
    id = (fileid){st.st_dev, st.st_ino, 1};
#endif
  return id;
}
static int same_file(const char *a, const char *b) {
  if (!strcmp(a, b))
    return 1;
  fileid x = file_id(a), y = file_id(b);
  return x.valid && y.valid && x.device == y.device && x.inode == y.inode;
}

// Detect colliding output paths before the batch starts writing.
#ifdef _WIN32
typedef wchar_t path_char;
#else
typedef char path_char;
#endif
typedef struct {
  path_char *path;
  fileid id;
  int input, job;
} filekey;
static int by_path(const void *a, const void *b) {
  const path_char *x = ((const filekey *)a)->path, *y = ((const filekey *)b)->path;
#ifdef _WIN32
  return CompareStringOrdinal(x, -1, y, -1, TRUE) - CSTR_EQUAL;
#else
  return strcmp(x, y);
#endif
}
static int by_id(const void *a, const void *b) {
  const fileid *x = &((const filekey *)a)->id, *y = &((const filekey *)b)->id;
  if (x->valid != y->valid)
    return x->valid - y->valid;
  if (x->device != y->device)
    return x->device < y->device ? -1 : 1;
  return x->inode < y->inode ? -1 : x->inode != y->inode;
}
#ifdef __APPLE__
static char *volume_name(const char *dir, const char *name) {
  int fold = pathconf(dir, _PC_CASE_SENSITIVE) == 0;
  struct statfs fs;
  if (!fold && (statfs(dir, &fs) || (strcmp(fs.f_fstypename, "apfs") && strcmp(fs.f_fstypename, "hfs"))))
    return strdup(name);
  CFStringRef original = CFStringCreateWithFileSystemRepresentation(NULL, name);
  if (!original)
    return strdup(name);
  CFMutableStringRef normalized = CFStringCreateMutableCopy(NULL, 0, original);
  CFRelease(original);
  if (!normalized)
    return NULL;
  if (fold)
    CFStringFold(normalized, kCFCompareCaseInsensitive, NULL);
  CFStringNormalize(normalized, kCFStringNormalizationFormD);
  CFIndex size = CFStringGetMaximumSizeOfFileSystemRepresentation(normalized);
  char *key = size > 0 ? malloc((size_t)size) : NULL;
  if (key && !CFStringGetFileSystemRepresentation(normalized, key, size))
    free(key), key = NULL;
  CFRelease(normalized);
  return key;
}
#endif
static path_char *full_path(const char *path) {
#ifdef _WIN32
  int count = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
  wchar_t *wide = count > 0 ? malloc((size_t)count * sizeof *wide) : NULL;
  if (!wide)
    return NULL;
  wchar_t *full = NULL;
  if (MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, path, -1, wide, count))
    full = _wfullpath(NULL, wide, 0);
  free(wide);
  wchar_t *slash = full ? wcsrchr(full, L'\\') : NULL;
  if (!slash)
    return full;
  wchar_t first = slash[1];
  slash[1] = 0;
  HANDLE dir = CreateFileW(full, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
  slash[1] = first;
  if (dir == INVALID_HANDLE_VALUE)
    return full;
  wchar_t parent[4096];
  size_t capacity = sizeof parent / sizeof *parent;
  DWORD len = GetFinalPathNameByHandleW(dir, parent, (DWORD)capacity, FILE_NAME_NORMALIZED);
  CloseHandle(dir);
  if (!len || len >= capacity)
    return full;
  size_t name_size = wcslen(slash + 1) + 1;
  wchar_t *resolved = malloc((len + name_size + 1) * sizeof *resolved);
  if (resolved) {
    wmemcpy(resolved, parent, len);
    if (parent[len - 1] != L'\\')
      resolved[len++] = L'\\';
    wmemcpy(resolved + len, slash + 1, name_size);
  }
  free(full);
  return resolved;
#else
  char *full = realpath(path, NULL);
  if (full)
    return full;
  char parent[4096];
  const char *base = strrchr(path, '/');
  int n = base ? (int)(base - path) : 1;
  snprintf(parent, sizeof parent, "%.*s", n ? n : 1, base ? path : ".");
  char *dir = realpath(parent, NULL);
  if (!dir)
    return strdup(path); // The writer will report the missing parent directory.
  base = base ? base + 1 : path;
#ifdef __APPLE__
  char *name = volume_name(dir, base);
  if (!name) {
    free(dir);
    return NULL;
  }
  base = name;
#endif
  size_t len = strlen(dir), size = len + strlen(base) + 2;
  full = malloc(size);
  if (full)
    snprintf(full, size, "%s%s%s", dir, dir[len - 1] == '/' ? "" : "/", base);
#ifdef __APPLE__
  free(name);
#endif
  free(dir);
  return full;
#endif
}
static int check_outputs(int n) {
  if (n < 2)
    return 0;
  filekey *keys = calloc((size_t)n * 2, sizeof *keys);
  if (!keys)
    return -1;
  int bad = 0;
  for (int i = 0; i < n * 2 && !bad; i++) {
    char out[4096];
    int job = i / 2, input = i & 1;
    const char *path = ins[job];
    if (!input) {
      if (out_path(path, out, sizeof out)) {
        bad = 1;
        break;
      }
      path = out;
    }
    if (!strcmp(path, "-")) {
      bad = 1;
      break;
    }
    keys[i] = (filekey){full_path(path), file_id(path), input, job};
    if (!keys[i].path)
      bad = 1;
  }
  for (int pass = 0; pass < 2 && !bad; pass++) {
    int (*cmp)(const void *, const void *) = pass ? by_id : by_path;
    qsort(keys, (size_t)n * 2, sizeof *keys, cmp);
    for (int i = 0, end; i < n * 2; i = end) {
      for (end = i + 1; end < n * 2 && !cmp(&keys[i], &keys[end]); end++) {
      }
      if (pass && !keys[i].id.valid)
        continue;
      int output = -1;
      for (int j = i; j < end; j++)
        if (!keys[j].input) {
          if (output >= 0)
            bad = 1;
          output = keys[j].job;
        }
      if (output >= 0)
        for (int j = i; j < end; j++)
          if (keys[j].job != output)
            bad = 1;
    }
  }
  for (int i = 0; i < n * 2; i++)
    free(keys[i].path);
  free(keys);
  return bad ? -1 : 0;
}

static void convert(const char *in) {
  double t0 = now_ms();
  buf enc = {0};
  char input_name[4096], output_name[4096];
  size_t input_len = 0;
  img im = {0};
  const char *rd = "", *wr = "";
  char out[4096];
  int f = im_load_file(in, &im, &input_len, &rd), fmt = ofmt >= 0 ? ofmt : f, i = 0;
  if (f < 0)
    goto fail;
  if (f == GIF)
    fputs("im: GIF conversion uses the first frame only\n", stderr);
  if (out_path(in, out, sizeof out)) {
    fprintf(stderr, "im: output path too long: %s\n", im_terminal_name(in, input_name, sizeof input_name));
    goto fail;
  }
  if (ofmt < 0 && fmt_from_ext(out) >= 0)
    fmt = fmt_from_ext(out);
  if (!inplace && strcmp(in, "-") && strcmp(out, "-") && same_file(out, in)) {
    fprintf(stderr, "im: %s: would overwrite input (add = to allow)\n",
            im_terminal_name(in, input_name, sizeof input_name));
    goto fail;
  }
  for (; i < nops; i++)
    if (apply(&im, &ops[i])) {
      fprintf(stderr, "im: %s: operation %d failed\n", im_terminal_name(in, input_name, sizeof input_name), i + 1);
      goto fail;
    }
  if (im_encode(&im, fmt, &opt, &enc, &wr)) {
    fprintf(stderr, "im: %s: cannot write %s\n", im_terminal_name(out, output_name, sizeof output_name),
            fmt_names[fmt]);
    goto fail;
  }
  if (write_file(out, &enc)) {
    fprintf(stderr, "im: %s: %s\n", im_terminal_name(out, output_name, sizeof output_name), strerror(errno));
    goto fail;
  }
  if (verbose)
    fprintf(stderr, "%s%s -> %s  %dx%d  %.1fK -> %.1fK  %.0fms  [%s > %s]%s\n", color_err ? "\033[2m" : "",
            im_terminal_name(in, input_name, sizeof input_name), im_terminal_name(out, output_name, sizeof output_name),
            im.w, im.h, input_len / 1024., enc.n / 1024., now_ms() - t0, rd, wr, color_err ? "\033[0m" : "");
  if (0)
  fail:
    atomic_fetch_add(&failures, 1);
  free(im.p), free(enc.p);
}
static void convert_range(void *ctx, int lo, int hi) {
  (void)ctx;
  for (int i = lo; i < hi; i++)
    convert(ins[i]);
}

typedef struct {
  int fmt, w, h, channels;
  size_t bytes;
  const char *decoder;
} image_info;

typedef struct {
  image_info *rows;
  int detail;
} info_job;

static void info_range(void *ctx, int lo, int hi) {
  info_job *job = ctx;
  for (int i = lo; i < hi; i++) {
    img im = {0};
    image_info *row = &job->rows[i];
    row->fmt = im_load_file(ins[i], &im, &row->bytes, &row->decoder);
    if (row->fmt < 0)
      atomic_fetch_add(&failures, 1);
    else {
      row->w = im.w;
      row->h = im.h;
      if (job->detail)
        row->channels = img_channels(&im);
    }
    free(im.p);
  }
}

static int info(int n, int detail) {
  image_info *rows = calloc((size_t)n, sizeof *rows);
  if (!rows)
    return fputs("im: out of memory\n", stderr), 2;
  info_job job = {rows, detail};
  par_jobs(n, info_range, &job);
  static const char *const ch[] = {"", "gray", "gray+alpha", "rgb", "rgba"};
  for (int i = 0; i < n; i++) {
    image_info *r = &rows[i];
    if (r->fmt < 0)
      continue;
    if (detail) {
      im_terminal_path(stdout, ins[i]);
      printf("  %s%dx%d%s  %s  %s  %.1fK  [%s]\n", color_out ? "\033[36m" : "", r->w, r->h, color_out ? "\033[0m" : "",
             fmt_names[r->fmt], ch[r->channels], r->bytes / 1024., r->decoder);
    } else
      printf("%dx%d  %s\n", r->w, r->h, fmt_names[r->fmt]);
  }
  free(rows);
  return failures ? 1 : 0;
}

static int diff(const char *a, const char *b) {
  img x = {0}, y = {0};
  int r = 2, mx;
  if (im_load_file(a, &x, NULL, NULL) >= 0 && im_load_file(b, &y, NULL, NULL) >= 0) {
    if (x.w != y.w || x.h != y.h)
      printf("size differs: %dx%d vs %dx%d\n", x.w, x.h, y.w, y.h), r = 1;
    else {
      double p = im_psnr(&x, &y, &mx);
      if (isinf(p))
        puts("identical"), r = 0;
      else
        printf("PSNR %.2f dB  max diff %d\n", p, mx), r = 1;
    }
  }
  free(x.p), free(y.p);
  return r;
}

static int make_sheet(int n, const sheet_options *layout) {
  int cols = layout->columns < n ? layout->columns : n;
  int rows = (n - 1) / cols + 1;
  int64_t width = (int64_t)cols * (layout->cell_w + (int64_t)layout->gap) + layout->gap;
  int64_t height = (int64_t)rows * (layout->cell_h + (int64_t)layout->gap) + layout->gap;
  if (width > INT_MAX || height > INT_MAX || width * height > 64000000 || !img_size_ok((int)width, (int)height))
    return fputs("im: contact sheet dimensions exceed the supported size (64 million pixels maximum)\n", stderr), 2;

  char output_name[4096], input_name[4096];
  if (strcmp(ofile, "-")) {
    for (int i = 0; i < n; i++) {
      if (strcmp(ins[i], "-") && same_file(ins[i], ofile)) {
        fprintf(stderr, "im: %s: contact sheet would overwrite an input\n",
                im_terminal_name(ofile, output_name, sizeof output_name));
        return 2;
      }
    }
  }

  double start = now_ms();
  img canvas = {0};
  buf encoded = {0};
  const char *encoder;
  int status = 1;
  if (img_alloc(&canvas, (int)width, (int)height))
    return fputs("im: cannot allocate contact sheet\n", stderr), 1;
  uint32_t color = layout->background;
  const uint8_t background[] = {color >> 24, color >> 16, color >> 8, color};
  for (size_t i = 0, pixels = (size_t)canvas.w * canvas.h; i < pixels; i++)
    memcpy(canvas.p + i * 4, background, 4);

  op fit = {.k = 'S', .a = layout->cell_w, .b = layout->cell_h};
  for (int i = 0; i < n; i++) {
    img tile = {0};
    if (im_load_file(ins[i], &tile, NULL, NULL) < 0)
      goto done;
    if ((tile.w > layout->cell_w || tile.h > layout->cell_h) && apply(&tile, &fit)) {
      fprintf(stderr, "im: %s: cannot resize contact sheet image\n",
              im_terminal_name(ins[i], input_name, sizeof input_name));
      free(tile.p);
      goto done;
    }
    int x = layout->gap + i % cols * (layout->cell_w + layout->gap) + (layout->cell_w - tile.w) / 2;
    int y = layout->gap + i / cols * (layout->cell_h + layout->gap) + (layout->cell_h - tile.h) / 2;
    for (int row = 0; row < tile.h; row++) {
      const uint8_t *src = tile.p + (size_t)row * tile.w * 4;
      uint8_t *dst = canvas.p + ((size_t)(y + row) * canvas.w + x) * 4;
      for (int col = 0; col < tile.w; col++, src += 4, dst += 4) {
        uint32_t rgba = (uint32_t)src[0] << 24 | (uint32_t)src[1] << 16 | (uint32_t)src[2] << 8 | src[3];
        im_edit_brush_pixel(dst, dst, rgba);
      }
    }
    free(tile.p);
  }

  if (im_encode(&canvas, ofmt, &opt, &encoded, &encoder)) {
    fprintf(stderr, "im: %s: cannot write %s\n", im_terminal_name(ofile, output_name, sizeof output_name),
            fmt_names[ofmt]);
    goto done;
  }
  if (write_file(ofile, &encoded)) {
    int error = errno;
    fprintf(stderr, "im: %s: %s\n", im_terminal_name(ofile, output_name, sizeof output_name), strerror(error));
    goto done;
  }
  if (verbose)
    fprintf(stderr, "%d image%s -> %s  %dx%d  %.1fK  %.0fms  [%s]\n", n, n == 1 ? "" : "s",
            im_terminal_name(ofile, output_name, sizeof output_name), canvas.w, canvas.h, encoded.n / 1024.,
            now_ms() - start, encoder);
  status = 0;
done:
  free(canvas.p);
  free(encoded.p);
  return status;
}

int main(int argc, char **argv) {
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
  if (argc == 3 && !strcmp(argv[1], "--clipboard-owner"))
    return view_clipboard_owner_run(argv[2]);
#endif
  int a = 1, verb = 0, n = 0, literal = 0, handoff = 0, siblings = 0;
  sheet_options layout = {4, 160, 120, 8, 0xFFFFFFFF};
  char display_path[4096];
  int first_verb = argc > 1 ? command_verb(argv[1]) : 0;
  // Viewers own the console modes they need for rendering.
  if (first_verb != 'T' && first_verb != 't' && first_verb != 'v') {
    color_out = imtools_terminal_color(stdout);
    color_err = imtools_terminal_color(stderr);
  }
#ifndef _WIN32
  mode_t mask = umask(0);
  umask(mask);
  im_create_mode = 0666 & ~mask;
#endif
  if (argc < 2)
    return usage(), 2;
  if (help_flag(argv[1]) || !strcmp(argv[1], "help"))
    return show_help(argc, argv);
  if (argc == 3 && strcmp(argv[1], "--") && help_flag(argv[2]) && help_for(argv[1]))
    return 0;
  if (!strcmp(argv[1], "-V") || !strcmp(argv[1], "--version"))
    return puts("im 1.0"), 0;
  if (argc == 3 && (!strcmp(argv[1], "formats") || !strcmp(argv[1], "--formats")) &&
      (!strcmp(argv[2], "--read") || !strcmp(argv[2], "--write"))) {
    int reading = !strcmp(argv[2], "--read");
    for (int i = 0; i < NFMT; i++)
      if (reading ? im_can_read(i) : im_can_write(i))
        puts(fmt_names[i]);
    return ferror(stdout) || fflush(stdout) ? 1 : 0;
  }
  if (!strcmp(argv[1], "--formats"))
    return puts("formats (codecs listed in order of preference)"), print_ladder(stdout), 0;
  if (argc == 2 && !strcmp(argv[1], "config"))
    return imtools_print_config_path();
  if (argc == 3 && !strcmp(argv[1], "config") && !strcmp(argv[2], "init"))
    return imtools_init_config();
  imtools_config_load(config_setting, NULL);
#ifdef _WIN32
  if (first_verb == 'v' && argc == 3 && !strcmp(argv[2], "--open"))
    return view_win32_open();
#endif
  verb = first_verb;
  int explicit_info = verb == 'i';
  if (verb)
    a++;
  ins = calloc((size_t)argc, sizeof *ins);
  if (!ins)
    return fputs("im: out of memory\n", stderr), 2;
  for (; a < argc; a++) {
    char *s = argv[a];
    op o;
    int fmt;
    if (literal) {
      ins[n++] = s;
      continue;
    }
    if (!strcmp(s, "--")) {
      literal = 1;
      continue;
    }
    // The viewer treats every remaining operand as a filename.
    if ((verb == 'v' || verb == 'T') && !strcmp(s, "--siblings")) {
      siblings = 1;
      continue;
    }
    if (verb == 'v' && !strcmp(s, "--handoff")) {
      handoff = 1;
      continue;
    }
    if (verb == 'v' || verb == 't' || verb == 'T') {
      ins[n++] = s;
      continue;
    }
    const char *value = NULL, *error = NULL;
    if (!strcmp(s, "-v") || !strcmp(s, "--verbose"))
      verbose = 1;
    else if (!strncmp(s, "-j", 2) || long_option(s, "--threads")) {
      value = option_value(argc, argv, &a);
      if (!value || !integer(&value, &im_threads) || *value || im_threads < 1 || im_threads > 64)
        return fputs("im: threads must be 1..64\n", stderr), 2;
    } else if (verb && verb != 's') {
      ins[n++] = s;
    } else if (!strcmp(s, "-o") || long_option(s, "--output")) {
      ofile = option_value(argc, argv, &a);
      if (!ofile || !*ofile)
        return fputs("im: --output needs a file\n", stderr), 2;
    } else if (long_option(s, "--quality")) {
      value = option_value(argc, argv, &a);
      double q;
      if (!value || !number(value, &q) || q < 0 || q > 100)
        return fputs("im: quality must be 0..100\n", stderr), 2;
      opt.q = (int)q;
    } else if (long_option(s, "--effort")) {
      value = option_value(argc, argv, &a);
      if (!value || value[0] < '0' || value[0] > '9' || value[1])
        return fputs("im: effort must be 0..9\n", stderr), 2;
      opt.effort = value[0] - '0';
    } else if (!strcmp(s, "--lossless"))
      opt.lossless = 1;
    else if (verb == 's') {
      if (long_option(s, "--columns")) {
        value = option_value(argc, argv, &a);
        if (!value || !integer(&value, &layout.columns) || *value || layout.columns < 1)
          return fputs("im: --columns needs a positive integer\n", stderr), 2;
      } else if (long_option(s, "--cell")) {
        value = option_value(argc, argv, &a);
        const char *end;
        if (!value || !geom(value, &layout.cell_w, &layout.cell_h, &end) || *end || !layout.cell_w || !layout.cell_h)
          return fputs("im: --cell needs a width and height (WxH)\n", stderr), 2;
      } else if (long_option(s, "--gap")) {
        value = option_value(argc, argv, &a);
        if (!value || !integer(&value, &layout.gap) || *value || layout.gap < 0)
          return fputs("im: --gap needs a nonnegative integer\n", stderr), 2;
      } else if (long_option(s, "--background")) {
        value = option_value(argc, argv, &a);
        if (value && !strcmp(value, "transparent"))
          layout.background = 0;
        else if (!value || im_edit_color(value, &layout.background))
          return fputs("im: --background needs RRGGBB, RRGGBBAA or transparent\n", stderr), 2;
      } else if (s[0] == '-' && s[1]) {
        fprintf(stderr, "im: %s: unknown contact sheet option\n",
                im_terminal_name(s, display_path, sizeof display_path));
        return 2;
      } else
        ins[n++] = s;
    } else if (!strcmp(s, "="))
      inplace = 1;
    else if (*s == '.' && (fmt = fmt_from_name(s)) >= 0)
      oext = s, ofmt = fmt;
    else if (parse_op(s, &o, &opt, &error)) {
      if (o.k != '-') {
        if (nops == 64)
          return fputs("im: too many operations (maximum 64)\n", stderr), 2;
        ops[nops++] = o;
      }
    } else if (error) {
      fprintf(stderr, "im: %s: %s\n", im_terminal_name(s, display_path, sizeof display_path), error);
      return 2;
    } else if (s[0] && im_path_separator(s[strlen(s) - 1]))
      odir = s;
    else
      ins[n++] = s;
  }
  if (verb == 'v' || verb == 't' || verb == 'T') {
    if (!n) {
      fprintf(stderr, "usage: im %s [--] FILE|DIR...\n", argv[1]);
      return 2;
    }
    int status = view_paths(ins, n, handoff ? -1 : verb == 'T' ? 2 : verb == 't', siblings);
    free(ins);
    return status;
  }
  if (verb == 'd') {
    if (n != 2)
      return fputs("usage: im d [--] A B\n", stderr), 2;
    if (!strcmp(ins[0], "-") && !strcmp(ins[1], "-"))
      return fputs("im: stdin can only be read once\n", stderr), 2;
    return diff(ins[0], ins[1]);
  }
  if (verb == 's' && (!ofile || !n))
    return fputs("usage: im sheet [options] -o OUTPUT [--] FILE...\n", stderr), 2;
  if (!verb && !odir && !ofile && n >= 2 && ((!oext && !inplace) || !strcmp(ins[n - 1], "-"))) {
    char *t = ins[--n];
    if (strcmp(t, "-") && is_dir(t))
      odir = t;
    else
      ofile = t;
  }
  if (!verb && n == 1 && !nops && !odir && !ofile && !oext && !inplace)
    verb = 'i';
  if (n < 1) {
    fputs(verb == 'i' ? "usage: im i [options] [--] FILE...\n" : "im: no input files (im -h for help)\n", stderr);
    return 2;
  }
  int stdin_seen = 0;
  for (int i = 0; i < n; i++) {
    struct stat st;
    if (!strcmp(ins[i], "-")) {
      if (stdin_seen++)
        return fputs("im: stdin can only be read once\n", stderr), 2;
    } else if (stat(ins[i], &st)) {
      int error = errno;
      fprintf(stderr, "im: %s: %s\n", im_terminal_name(ins[i], display_path, sizeof display_path),
              verb == 's' ? strerror(error) : "no such file or unknown operation");
      return 2;
    } else if (verb == 's' && S_ISDIR(st.st_mode)) {
      fprintf(stderr, "im: %s: contact sheet inputs must be image files\n",
              im_terminal_name(ins[i], display_path, sizeof display_path));
      return 2;
    }
  }
  if (verb == 'i') {
    int status = info(n, explicit_info || verbose);
    free(ins);
    return status;
  }
  if (!odir && !ofile && !oext && !inplace) {
    fputs("im: no target: add .ext, dir/, out.ext, = or - (im -h)\n", stderr);
    return 2;
  }
  if (n == 1 && !strcmp(ins[0], "-") && !ofile && !odir)
    ofile = "-";
  if (ofile && n > 1 && verb != 's') {
    fputs("im: several inputs need a .ext or dir/ target\n", stderr);
    return 2;
  }
  if (ofile && odir)
    return fputs("im: choose one output file or directory\n", stderr), 2;
  int extfmt = ofile ? fmt_from_ext(ofile) : -1;
  if (ofile && ofmt < 0 && strcmp(ofile, "-") && extfmt < 0) {
    fprintf(stderr, "im: %s: unknown output format\n", im_terminal_name(ofile, display_path, sizeof display_path));
    return 2;
  }
  if (ofmt >= 0 && extfmt >= 0 && extfmt != ofmt) {
    fprintf(stderr, "im: %s: output extension conflicts with .%s target\n",
            im_terminal_name(ofile, display_path, sizeof display_path), fmt_names[ofmt]);
    return 2;
  }
  if (ofmt < 0)
    ofmt = extfmt;
  if (verb == 's' && ofmt < 0)
    ofmt = PNG;
  if (ofmt >= 0 && !im_can_write(ofmt)) {
    fprintf(stderr, "im: cannot write %s: encoder unavailable in this build\n", fmt_names[ofmt]);
    return 1;
  }
  if (verb == 's') {
    int status = make_sheet(n, &layout);
    free(ins);
    return status;
  }
  if (odir && !is_dir(odir) && mkdir(odir, 0777) && errno != EEXIST) {
    fprintf(stderr, "im: %s: %s\n", im_terminal_name(odir, display_path, sizeof display_path), strerror(errno));
    return 2;
  }
  if (check_outputs(n))
    return fputs("im: cannot plan batch: overlapping paths, stdin, long paths or allocation failure\n", stderr), 2;
  par_jobs(n, convert_range, NULL);
  return failures ? 1 : 0;
}
