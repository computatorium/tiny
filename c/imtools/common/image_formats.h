#ifndef IMTOOLS_IMAGE_FORMATS_H
#define IMTOOLS_IMAGE_FORMATS_H

#include <stddef.h>
#ifdef _WIN32
#include <string.h>
#define IMTOOLS_FORMAT_COMPARE _stricmp
#else
#include <strings.h>
#define IMTOOLS_FORMAT_COMPARE strcasecmp
#endif

#define IMTOOLS_IMAGE_FORMATS(X)                                                                                       \
  X(PNG, "png", "image/png")                                                                                           \
  X(JPG, "jpg", "image/jpeg")                                                                                          \
  X(WEBP, "webp", "image/webp")                                                                                        \
  X(AVIF, "avif", "image/avif")                                                                                        \
  X(JXL, "jxl", "image/jxl")                                                                                           \
  X(BMP, "bmp", "image/bmp")                                                                                           \
  X(PPM, "ppm", "image/x-portable-pixmap")                                                                             \
  X(PGM, "pgm", "image/x-portable-graymap")                                                                            \
  X(PAM, "pam", "image/x-portable-arbitrarymap")                                                                       \
  X(QOI, "qoi", "image/qoi")                                                                                           \
  X(TGA, "tga", "image/x-tga")                                                                                         \
  X(GIF, "gif", "image/gif")                                                                                           \
  X(HEIC, "heic", "image/heic")                                                                                        \
  X(TIFF, "tiff", "image/tiff")                                                                                        \
  X(SVG, "svg", "image/svg+xml")                                                                                       \
  X(ICO, "ico", "image/vnd.microsoft.icon")                                                                            \
  X(ICNS, "icns", "image/icns")                                                                                        \
  X(PSD, "psd", "image/vnd.adobe.photoshop")                                                                           \
  X(HDR, "hdr", "image/vnd.radiance")                                                                                  \
  X(EXR, "exr", "image/x-exr")                                                                                         \
  X(PBM, "pbm", "image/x-portable-bitmap")                                                                             \
  X(JP2, "jp2", "image/jp2")                                                                                           \
  X(J2K, "j2k", "image/j2c")                                                                                           \
  X(RAW, "raw", "image/x-dcraw")                                                                                       \
  X(PDF, "pdf", "application/pdf")

#define IMTOOLS_FORMAT_ID(id, ext, mime) IMTOOLS_FMT_##id,
enum { IMTOOLS_IMAGE_FORMATS(IMTOOLS_FORMAT_ID) IMTOOLS_FMT_COUNT };
#undef IMTOOLS_FORMAT_ID

#define IMTOOLS_FORMAT_EXT(id, ext, mime) ext,
static const char *const imtools_format_ext[] = {IMTOOLS_IMAGE_FORMATS(IMTOOLS_FORMAT_EXT)};
#undef IMTOOLS_FORMAT_EXT

static inline int imtools_format_from_name(const char *name) {
  if (*name == '.')
    name++;
  static const struct {
    const char *ext;
    int fmt;
  } alias[] = {
      {"jpeg", IMTOOLS_FMT_JPG}, {"jfif", IMTOOLS_FMT_JPG}, {"pnm", IMTOOLS_FMT_PPM}, {"heif", IMTOOLS_FMT_HEIC},
      {"tif", IMTOOLS_FMT_TIFF}, {"rgbe", IMTOOLS_FMT_HDR}, {"j2c", IMTOOLS_FMT_J2K}, {"jpc", IMTOOLS_FMT_J2K},
      {"dng", IMTOOLS_FMT_RAW},  {"cr2", IMTOOLS_FMT_RAW},  {"cr3", IMTOOLS_FMT_RAW}, {"crw", IMTOOLS_FMT_RAW},
      {"nef", IMTOOLS_FMT_RAW},  {"nrw", IMTOOLS_FMT_RAW},  {"arw", IMTOOLS_FMT_RAW}, {"raf", IMTOOLS_FMT_RAW},
      {"orf", IMTOOLS_FMT_RAW},  {"rw2", IMTOOLS_FMT_RAW},  {"pef", IMTOOLS_FMT_RAW}};
  for (int i = 0; i < IMTOOLS_FMT_COUNT; i++)
    if (!IMTOOLS_FORMAT_COMPARE(name, imtools_format_ext[i]))
      return i;
  for (size_t i = 0; i < sizeof alias / sizeof *alias; i++)
    if (!IMTOOLS_FORMAT_COMPARE(name, alias[i].ext))
      return alias[i].fmt;
  return -1;
}

#undef IMTOOLS_FORMAT_COMPARE
#endif
