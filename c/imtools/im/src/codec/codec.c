#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "im.h"
#include "../../../common/terminal.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define strcasecmp _stricmp
#else
#include <strings.h>
#include <unistd.h>
#endif

int fmt_from_name(const char *name) { return imtools_format_from_name(name); }

int fmt_from_ext(const char *path) {
  const char *dot = strrchr(path, '.');
  return dot ? fmt_from_name(dot) : -1;
}

static int xml_space(uint8_t c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static size_t xml_start(const uint8_t *d, size_t n) {
  size_t p = n >= 3 && !memcmp(d, "\xef\xbb\xbf", 3) ? 3 : 0;
  while (p < n && xml_space(d[p]))
    p++;
  return p;
}

static int svg_signature(const uint8_t *d, size_t n) {
  for (size_t p = xml_start(d, n); p < n && d[p] == '<';) {
    const char *end;
    if (n - p >= 2 && d[p + 1] == '?')
      end = "?>", p += 2;
    else if (n - p >= 4 && !memcmp(d + p, "<!--", 4))
      end = "-->", p += 4;
    else {
      if (n - p > 9 && !memcmp(d + p, "<!DOCTYPE", 9) && xml_space(d[p + 9])) {
        p += 9;
        while (p < n && xml_space(d[p]))
          p++;
      } else
        p++;
      return n - p >= 4 && !memcmp(d + p, "svg", 3) && (xml_space(d[p + 3]) || d[p + 3] == '>' || d[p + 3] == '/');
    }
    size_t len = strlen(end);
    while (n - p >= len && memcmp(d + p, end, len))
      p++;
    if (n - p < len)
      break;
    p += len;
    while (p < n && xml_space(d[p]))
      p++;
  }
  return 0;
}

// ISO BMFF uses a size of zero for a box extending to EOF and one for a 64-bit size.
static size_t bmff_size(const uint8_t *d, size_t n, size_t *header) {
  if (n < 8)
    return 0;
  uint64_t size = (uint32_t)d[0] << 24 | (uint32_t)d[1] << 16 | (uint32_t)d[2] << 8 | d[3];
  *header = 8;
  if (size == 0)
    return n;
  if (size == 1) {
    if (n < 16)
      return 0;
    *header = 16;
    size = 0;
    for (int i = 8; i < 16; i++)
      size = size << 8 | d[i];
  }
  return size >= *header && size <= n ? (size_t)size : 0;
}

#ifdef __APPLE__
static const uint8_t *bmff_find(const uint8_t *d, size_t n, const char *type, size_t *payload) {
  while (n) {
    size_t header, size = bmff_size(d, n, &header);
    if (!size)
      break;
    if (!memcmp(d + 4, type, 4)) {
      *payload = size - header;
      return d + header;
    }
    d += size;
    n -= size;
  }
  return NULL;
}

int bmff_has_premultiplied_item(const uint8_t *d, size_t n) {
  // meta and iref are FullBoxes with a four-byte version/flags prefix.
  const uint8_t *meta = bmff_find(d, n, "meta", &n);
  const uint8_t *refs = meta && n >= 4 ? bmff_find(meta + 4, n - 4, "iref", &n) : NULL;
  return refs && n >= 4 && bmff_find(refs + 4, n - 4, "prem", &n);
}
#endif

static unsigned tiff16(const uint8_t *p, int le) {
  return le ? (unsigned)p[0] | (unsigned)p[1] << 8 : (unsigned)p[0] << 8 | p[1];
}
static uint32_t tiff32(const uint8_t *p, int le) {
  return le ? tiff16(p, le) | (uint32_t)tiff16(p + 2, le) << 16 : (uint32_t)tiff16(p, le) << 16 | tiff16(p + 2, le);
}

static const uint8_t *tiff_entry_at(const uint8_t *t, size_t n, size_t ifd, unsigned tag) {
  int le = t[0] == 'I';
  if (ifd < 8 || ifd > n - 2)
    return NULL;
  unsigned entries = tiff16(t + ifd, le);
  for (size_t p = ifd + 2; entries-- && n - p >= 12; p += 12)
    if (tiff16(t + p, le) == tag)
      return t + p;
  return NULL;
}

static int classic_tiff(const uint8_t *t, size_t n) {
  return n >= 8 && (!memcmp(t, "II*\0", 4) || !memcmp(t, "MM\0*", 4));
}

static int tiff_is_raw(const uint8_t *t, size_t n) {
  int le = t[0] == 'I';
  size_t first = tiff32(t + 4, le);
  if (tiff_entry_at(t, n, first, 50706)) // DNG identifies itself with the DNGVersion tag.
    return 1;
  const uint8_t *sub = tiff_entry_at(t, n, first, 330);
  uint32_t count = sub && tiff16(sub + 2, le) == 4 ? tiff32(sub + 4, le) : 0;
  const uint8_t *offsets = NULL;
  if (count == 1)
    offsets = sub + 8;
  else if (count) {
    size_t off = tiff32(sub + 8, le);
    if (off > n || count > (n - off) / 4)
      count = 0;
    else
      offsets = t + off;
  }
  // A camera TIFF can store an RGB thumbnail before the sensor image directory.
  for (unsigned i = 0; i <= count && i <= 16; i++) {
    size_t ifd = i ? tiff32(offsets + (i - 1) * 4, le) : first;
    const uint8_t *photo = tiff_entry_at(t, n, ifd, 262);
    if (photo && tiff16(photo + 2, le) == 3 && tiff32(photo + 4, le) == 1) {
      unsigned v = tiff16(photo + 8, le);
      if (v == 32803 || v == 34892) // These photometric values mark a color filter array or linear raw image.
        return 1;
    }
  }
  return 0;
}

int fmt_sniff(const uint8_t *d, size_t n) {
  if (n >= 12 && !memcmp(d, "\0\0\0\x0cjP  \r\n\x87\n", 12))
    return JP2;
  if (n >= 4 && !memcmp(d, "\xff\x4f\xff\x51", 4))
    return J2K;
  if (n >= 5 && !memcmp(d, "%PDF-", 5))
    return PDF;
  if ((n >= 12 && !memcmp(d, "II*\0", 4) && !memcmp(d + 8, "CR\2\0", 4)) ||
      (n >= 14 && !memcmp(d, "FUJIFILMCCD-RAW", 14)) || (n >= 14 && !memcmp(d + 6, "HEAPCCDR", 8)) ||
      (n >= 4 && (!memcmp(d, "IIRO", 4) || !memcmp(d, "IIRS", 4) || !memcmp(d, "MMOR", 4))))
    return RAW;
  if (n >= 6 && !memcmp(d, "\0\0\1\0", 4) && (d[4] || d[5]))
    return ICO;
  if (n >= 8 && !memcmp(d, "icns", 4))
    return ICNS;
  if (n >= 26 && !memcmp(d, "8BPS\0\1", 6))
    return PSD;
  if (n >= 10 && (!memcmp(d, "#?RADIANCE", 10) || !memcmp(d, "#?RGBE", 6)))
    return HDR;
  if (n >= 8 && !memcmp(d, "\x76\x2f\x31\x01", 4))
    return EXR;
  if (svg_signature(d, n))
    return SVG;
  if (n >= 4 && !memcmp(d, "\x89PNG", 4))
    return PNG;
  if (n >= 3 && !memcmp(d, "\xff\xd8\xff", 3))
    return JPG;
  if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4))
    return WEBP;
  if ((n >= 2 && !memcmp(d, "\xff\x0a", 2)) || (n >= 8 && !memcmp(d, "\0\0\0\x0cJXL ", 8)))
    return JXL;
  if (n >= 4 && !memcmp(d, "GIF8", 4))
    return GIF;
  if (n >= 4 && !memcmp(d, "qoif", 4))
    return QOI;
  if (n >= 2 && !memcmp(d, "BM", 2))
    return BMP;
  if (n >= 4 && (!memcmp(d, "II*\0", 4) || !memcmp(d, "MM\0*", 4) || !memcmp(d, "II+\0", 4) || !memcmp(d, "MM\0+", 4)))
    return classic_tiff(d, n) && tiff_is_raw(d, n) ? RAW : TIFF;
  if (n >= 3 && d[0] == 'P' && d[1] >= '1' && d[1] <= '7' && (d[2] == ' ' || (d[2] >= '\t' && d[2] <= '\r')))
    return d[1] == '1' || d[1] == '4' ? PBM : d[1] == '7' ? PAM : d[1] == '2' || d[1] == '5' ? PGM : PPM;
  if (n >= 16 && !memcmp(d + 4, "ftyp", 4)) {
    size_t header, len = bmff_size(d, n, &header);
    if (!len || len - header < 8 || len % 4)
      return -1;
    int heic = 0;
    for (size_t i = header; i < len; i += 4) {
      if (i == header + 4)
        continue; // The minor version occupies the slot after the major brand.
      if (!memcmp(d + i, "crx ", 4))
        return RAW;
      if (!memcmp(d + i, "avif", 4) || !memcmp(d + i, "avis", 4))
        return AVIF;
      heic |= !memcmp(d + i, "heic", 4) || !memcmp(d + i, "heix", 4) || !memcmp(d + i, "hevc", 4) ||
              !memcmp(d + i, "hevx", 4) || !memcmp(d + i, "msf1", 4) || !memcmp(d + i, "mif1", 4);
    }
    if (heic)
      return HEIC;
  }
  return n >= 26 && !memcmp(d + n - 18, "TRUEVISION-XFILE.", 18) ? TGA : -1;
}

static int format_with_hint(int detected, int hint) {
  return detected < 0 || (detected == TIFF && hint == RAW) ? hint : detected;
}

void buf_put(buf *b, const void *p, size_t n) {
  if (!n)
    return;
  memcpy(buf_room(b, n), p, n);
  b->n += n;
}
uint8_t *buf_try_room(buf *b, size_t n) {
  if (n > SIZE_MAX - b->n) {
    errno = EOVERFLOW;
    return NULL;
  }
  if (b->cap - b->n < n) {
    size_t cap = b->cap ? b->cap : 4096;
    while (cap - b->n < n) {
      if (cap > SIZE_MAX / 2) {
        cap = b->n + n;
        break;
      }
      cap *= 2;
    }
    uint8_t *p = realloc(b->p, cap);
    if (!p)
      return NULL;
    b->p = p, b->cap = cap;
  }
  return b->p ? b->p + b->n : NULL;
}

uint8_t *buf_room(buf *b, size_t n) {
  uint8_t *p = buf_try_room(b, n);
  if (!p && n) {
    fputs(errno == EOVERFLOW ? "im: buffer too large\n" : "im: out of memory\n", stderr);
    exit(2);
  }
  return p;
}

static uint64_t regular_size(FILE *f) {
#ifdef _WIN32
  struct _stat64 st;
  if (!_fstat64(_fileno(f), &st) && (st.st_mode & _S_IFMT) == _S_IFREG && st.st_size > 0)
#else
  struct stat st;
  if (!fstat(fileno(f), &st) && S_ISREG(st.st_mode) && st.st_size > 0)
#endif
    return (uint64_t)st.st_size;
  return 0;
}

static int read_stream(FILE *f, int hint, buf *b, size_t max_bytes) {
  uint8_t head[4096];
  size_t n = fread(head, 1, sizeof head, f);
  if (ferror(f))
    return -1;
  int fmt = fmt_sniff(head, n);
  if (fmt < 0) {
    size_t p = xml_start(head, n);
    fmt = hint;
    if (p == n || (head[p] == '<' && (n - p == 1 || head[p + 1] == '?' || head[p + 1] == '!' || head[p + 1] == 's')))
      fmt = SVG;
  }
  fmt = format_with_hint(fmt, hint);
  size_t limit = fmt == SVG                 ? SVG_INPUT_LIMIT
                 : fmt == EXR               ? EXR_INPUT_LIMIT
                 : fmt == PDF               ? PDF_INPUT_LIMIT
                 : fmt == RAW               ? RAW_INPUT_LIMIT
                 : fmt == JP2 || fmt == J2K ? JP2_INPUT_LIMIT
                                            : SIZE_MAX;
  if (limit > max_bytes)
    limit = max_bytes;
  uint64_t size = n == sizeof head && f != stdin ? regular_size(f) : n;
  if (size > limit) {
    errno = EFBIG;
    return -1;
  }
  b->cap = size > n ? (size_t)size : n ? n : 1;
  if (!(b->p = malloc(b->cap)))
    return -1;
  memcpy(b->p, head, n);
  b->n = n;
  while (!feof(f) && !ferror(f)) {
    if (b->n == b->cap) {
      int next = getc(f);
      if (next == EOF)
        break;
      if (b->n == limit) {
        errno = EFBIG;
        return -1;
      }
      size_t cap = b->cap <= limit / 2 ? b->cap * 2 : limit;
      uint8_t *data = realloc(b->p, cap);
      if (!data)
        return -1;
      b->p = data;
      b->cap = cap;
      b->p[b->n++] = (uint8_t)next;
    }
    b->n += fread(b->p + b->n, 1, b->cap - b->n, f);
  }
  return ferror(f) ? -1 : 0;
}

static int read_file(const char *path, buf *b) {
  if (!strcmp(path, "-")) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    return read_stream(stdin, -1, b, SIZE_MAX);
  }
  FILE *f = fopen(path, "rb");
  if (!f)
    return -1;
  int result = read_stream(f, fmt_from_ext(path), b, SIZE_MAX);
  int error = errno;
  fclose(f);
  errno = error;
  return result;
}

static _Thread_local uint64_t pixel_limit = 1ull << 31;

int img_size_ok(int w, int h) {
  return w > 0 && h > 0 && w <= INT_MAX / 16 && h <= INT_MAX / 16 && (uint64_t)w * h <= pixel_limit &&
         (uint64_t)w * h <= SIZE_MAX / 4;
}
#ifndef _WIN32
unsigned im_create_mode = 0600;
#endif

int img_alloc(img *im, int w, int h) {
  if (!img_size_ok(w, h))
    return -1;
  im->w = w, im->h = h;
  return (im->p = malloc((size_t)w * h * 4)) ? 0 : -1;
}

int img_channels(const img *im) {
  size_t count = (size_t)im->w * im->h;
  const uint8_t *p = im->p;
  uint8_t alpha = 255, color = 0;
  while (count && (alpha == 255 || !color)) {
    size_t batch = count < 256 ? count : 256;
    for (size_t i = 0; i < batch; i++, p += 4) {
      alpha &= p[3];
      color |= (p[0] ^ p[1]) | (p[1] ^ p[2]);
    }
    count -= batch;
  }
  return (color ? 3 : 1) + (alpha != 255);
}

void pack_row(uint8_t *d, const uint8_t *s, int w, int nc) {
  if (nc == 4) {
    memcpy(d, s, (size_t)w * 4);
  } else if (nc == 1) {
    for (int x = 0; x < w; x++, s += 4)
      d[x] = s[0];
  } else if (nc == 2) {
    for (int x = 0; x < w; x++, s += 4, d += 2)
      d[0] = s[0], d[1] = s[3];
  } else {
    for (int x = 0; x < w; x++, s += 4, d += 3)
      d[0] = s[0], d[1] = s[1], d[2] = s[2];
  }
}

void unpack_pixels(uint8_t *d, const uint8_t *s, size_t count, int channels) {
  if (channels == 4) {
    memcpy(d, s, count * 4);
  } else if (channels == 3) {
    for (size_t i = 0; i < count; i++, s += 3, d += 4) {
      memcpy(d, s, 3);
      d[3] = 255;
    }
  } else if (channels == 2) {
    for (size_t i = 0; i < count; i++, s += 2, d += 4) {
      d[0] = d[1] = d[2] = s[0];
      d[3] = s[1];
    }
  } else {
    for (size_t i = 0; i < count; i++, s++, d += 4) {
      d[0] = d[1] = d[2] = *s;
      d[3] = 255;
    }
  }
}

static int builtin_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  switch (fmt) {
  case PNG:
    return png_dec(d, n, o);
  case BMP:
    return bmp_dec(d, n, o);
  case PBM:
  case PPM:
  case PGM:
  case PAM:
    return pnm_dec(d, n, o);
  case QOI:
    return qoi_dec(d, n, o);
  case TGA:
    return tga_dec(d, n, o);
  case GIF:
    return gif_dec(d, n, o);
  case ICO:
    return ico_dec(d, n, o);
  case ICNS:
    return icns_dec(d, n, o);
  case PSD:
    return psd_dec(d, n, o);
  case HDR:
    return hdr_dec(d, n, o);
  }
  return -1;
}
static int builtin_enc(const img *im, int fmt, const wopt *o, buf *out) {
  switch (fmt) {
  case PNG:
    return png_enc(im, o->effort, out);
  case BMP:
    return bmp_enc(im, out);
  case PBM:
  case PPM:
  case PGM:
  case PAM:
    return pnm_enc(im, fmt, out);
  case QOI:
    return qoi_enc(im, out);
  case TGA:
    return tga_enc(im, out);
  case ICO:
    return ico_enc(im, out);
  case ICNS:
    return icns_enc(im, out);
  case PSD:
    return psd_enc(im, out);
  case HDR:
    return hdr_enc(im, out);
  }
  return -1;
}
#define BUILTIN                                                                                                        \
  (BIT(PNG) | BIT(BMP) | BIT(PBM) | BIT(PPM) | BIT(PGM) | BIT(PAM) | BIT(QOI) | BIT(TGA) | BIT(ICO) | BIT(ICNS) |      \
   BIT(PSD) | BIT(HDR))
static const rung rung_builtin = {"built-in", BUILTIN | BIT(GIF), BUILTIN, builtin_dec, builtin_enc};

extern const rung rung_turbojpeg, rung_webp, rung_avif, rung_jxl, rung_svg, rung_exr, rung_imageio, rung_wic;
extern const rung rung_tiff, rung_heif, rung_giflib, rung_openjpeg, rung_pdf, rung_raw;
static const rung *const ladder[] = {
    &rung_builtin,
#ifdef HAVE_OPENJPEG
    &rung_openjpeg,
#endif
#ifdef HAVE_POPPLER
    &rung_pdf,
#endif
#ifdef HAVE_LIBRAW
    &rung_raw,
#endif
#ifdef HAVE_TIFF
    &rung_tiff,
#endif
#ifdef HAVE_HEIF
    &rung_heif,
#endif
#ifdef HAVE_WEBP
    &rung_webp,
#endif
#ifdef HAVE_AVIF
    &rung_avif,
#endif
#ifdef HAVE_JXL
    &rung_jxl,
#endif
#ifdef __APPLE__
    &rung_imageio,
#endif
#ifdef _WIN32
    &rung_wic,
#endif
#ifdef HAVE_TURBOJPEG
    &rung_turbojpeg,
#endif
#ifdef HAVE_GIFLIB
    &rung_giflib,
#endif
#ifdef HAVE_RSVG
    &rung_svg,
#endif
#ifdef HAVE_OPENEXR
    &rung_exr,
#endif
};
#define NRUNG (int)(sizeof ladder / sizeof *ladder)

static int supports(const rung *r, int fmt, int write) {
  unsigned bit = BIT(fmt);
  if (!((write ? r->wr : r->rd) & bit))
    return 0;
#ifdef __APPLE__
  if (r == &rung_imageio) {
    extern unsigned imageio_caps(int write);
    return !!(imageio_caps(write) & bit);
  }
#endif
#ifdef _WIN32
  if (r == &rung_wic) {
    extern unsigned wic_caps(int write);
    return !!(wic_caps(write) & bit);
  }
#endif
#ifdef HAVE_HEIF
  if (r == &rung_heif) {
    extern int heif_available(int write);
    return heif_available(write);
  }
#endif
#ifdef HAVE_AVIF
  if (r == &rung_avif) {
    extern int avif_available(int write);
    return avif_available(write);
  }
#endif
  return 1;
}

static int skipped(const rung *r) {
  const char *s = getenv("IM_SKIP");
  size_t n = strlen(r->name);
  while (s && *s) {
    size_t len = strcspn(s, ",");
    if (len == n && !memcmp(s, r->name, n))
      return 1;
    s += len + (s[len] == ',');
  }
  return 0;
}

const uint8_t *jpeg_app_data(const uint8_t *d, size_t n, unsigned marker, const char *prefix, size_t prefix_len,
                             size_t *payload_len) {
  for (size_t p = 2; p < n && d[p] == 0xff;) {
    while (p < n && d[p] == 0xff)
      p++;
    if (p == n)
      break;
    unsigned id = d[p++];
    if (id == 0xda || id == 0xd9)
      break;
    if (id <= 1 || (id >= 0xd0 && id <= 0xd8))
      continue;
    if (n - p < 2)
      break;
    size_t len = (size_t)d[p] << 8 | d[p + 1];
    if (len < 2 || len > n - p)
      break;
    if (id == marker && prefix_len <= len - 2 && !memcmp(d + p + 2, prefix, prefix_len)) {
      *payload_len = len - 2 - prefix_len;
      return d + p + 2 + prefix_len;
    }
    p += len;
  }
  return NULL;
}

static int exif_orientation(const uint8_t *d, size_t n) {
  size_t tl;
  const uint8_t *t = jpeg_app_data(d, n, 0xe1, "Exif\0\0", 6, &tl);
  const uint8_t *e = t && classic_tiff(t, tl) ? tiff_entry_at(t, tl, tiff32(t + 4, t[0] == 'I'), 0x112) : NULL;
  if (!e)
    return 1;
  int le = t[0] == 'I';
  if (tiff16(e + 2, le) != 3 || tiff32(e + 4, le) != 1)
    return 1;
  unsigned o = tiff16(e + 8, le);
  return o >= 1 && o <= 8 ? (int)o : 1;
}
int im_orient(img *im, int o) {
  if (o == 2 || o == 4)
    im_flip(im, o == 4);
  if (o == 3)
    return im_rotate(im, 180);
  if (o >= 5 && o <= 8 && im_rotate(im, o <= 6 ? 90 : 270))
    return -1;
  if (o == 5 || o == 7)
    im_flip(im, 0);
  return 0;
}

static int can_use_format(int fmt, int write) {
  if (fmt < 0 || fmt >= NFMT)
    return 0;
  for (int i = 0; i < NRUNG; i++)
    if (!skipped(ladder[i]) && supports(ladder[i], fmt, write))
      return 1;
  return 0;
}

int im_can_read(int fmt) { return can_use_format(fmt, 0); }
int im_can_write(int fmt) { return can_use_format(fmt, 1); }

static int complete_bmff(const uint8_t *d, size_t n) {
  while (n) {
    size_t header, size = bmff_size(d, n, &header);
    if (!size)
      return 0;
    d += size;
    n -= size;
  }
  return 1;
}

int im_decode(const uint8_t *d, size_t n, int fmt, img *out, const char **by) {
  int f = format_with_hint(fmt_sniff(d, n), fmt);
  if ((f == AVIF || f == HEIC) && !complete_bmff(d, n))
    return -1;
  // A built-in decoder error is final unless IM_SKIP explicitly disables that backend.
  if (f < 0 || f >= NFMT)
    return -1;
  if ((rung_builtin.rd & BIT(f)) && !skipped(&rung_builtin)) {
    if (builtin_dec(d, n, f, out)) {
      *out = (img){0};
      return -1;
    }
    if (by)
      *by = rung_builtin.name;
    return f;
  }
  for (int i = 0; i < NRUNG; i++) {
    if (!supports(ladder[i], f, 0) || skipped(ladder[i]))
      continue;
    if (ladder[i]->dec(d, n, f, out)) {
      *out = (img){0};
      continue;
    }
    if (f == JPG && im_orient(out, exif_orientation(d, n))) {
      free(out->p);
      *out = (img){0};
      return -1;
    }
    if (by)
      *by = ladder[i]->name;
    return f;
  }
  return -1;
}

int im_load_file(const char *path, img *im, size_t *bytes, const char **by) {
  buf data = {0};
  int fmt = -1;
  const char *error = NULL, *unavailable = NULL;
  if (read_file(path, &data))
    error = strerror(errno);
  else {
    int ext = fmt_from_ext(path);
    fmt = im_decode(data.p, data.n, ext, im, by);
    if (fmt < 0) {
      int hint = format_with_hint(fmt_sniff(data.p, data.n), ext);
      if (hint >= 0 && !im_can_read(hint))
        unavailable = fmt_names[hint], error = "decoder unavailable in this build";
      else
        error = "unsupported or corrupt image";
    }
  }
  if (error) {
    char name[4096];
    fprintf(stderr, "im: %s: %s%s%s\n", im_terminal_name(path, name, sizeof name), unavailable ? unavailable : "",
            unavailable ? " " : "", error);
  }
  if (bytes)
    *bytes = data.n;
  free(data.p);
  return fmt;
}

int im_load_preview(const char *path, img *im) {
  enum { MAX_BYTES = 64 * 1024 * 1024, MAX_PIXELS = 32 * 1024 * 1024 };
#ifdef _WIN32
  struct _stat64 st;
  if (_stat64(path, &st) || (st.st_mode & _S_IFMT) != _S_IFREG)
    return -1;
  FILE *file = fopen(path, "rb");
#else
  int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0)
    return -1;
  FILE *file = fdopen(fd, "rb");
  if (!file)
    close(fd);
#endif
  if (!file)
    return -1;
  int ext = fmt_from_ext(path), fmt = -1;
  uint64_t size = regular_size(file);
  buf data = {0};
  if (size && size <= MAX_BYTES && !read_stream(file, ext, &data, MAX_BYTES)) {
    uint64_t previous_limit = pixel_limit;
    pixel_limit = MAX_PIXELS;
    fmt = im_decode(data.p, data.n, ext, im, NULL);
    pixel_limit = previous_limit;
  }
  free(data.p);
  fclose(file);
  return fmt;
}

int im_encode(const img *im, int fmt, const wopt *o, buf *out, const char **by) {
  if (fmt < 0 || fmt >= NFMT)
    return -1;
  for (int i = 0; i < NRUNG; i++)
    if (!skipped(ladder[i]) && supports(ladder[i], fmt, 1)) {
      size_t n0 = out->n;
      if (!ladder[i]->enc(im, fmt, o, out)) {
        if (by)
          *by = ladder[i]->name;
        return 0;
      }
      out->n = n0;
    }
  return -1;
}

void print_format(FILE *f, int k) {
  if (k < 0 || k >= NFMT)
    return;
  fprintf(f, "  %-5s", fmt_names[k]);
  for (int w = 0; w < 2; w++) {
    char line[128] = "";
    size_t len = 0;
    for (int i = 0; i < NRUNG; i++)
      if (supports(ladder[i], k, w) && !skipped(ladder[i]) && len < sizeof line)
        len += (size_t)snprintf(line + len, sizeof line - len, "%s%s", len ? ">" : "", ladder[i]->name);
    fprintf(f, w ? "  write: %s\n" : " read: %-28s", *line ? line : "-");
  }
}

void print_ladder(FILE *f) {
  for (int k = 0; k < NFMT; k++)
    print_format(f, k);
  fprintf(f, "  (png deflate: %s)\n", deflate_name);
}
