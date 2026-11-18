#include "im.h"
#include <ApplicationServices/ApplicationServices.h>
#include <ImageIO/ImageIO.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>

static CFStringRef imageio_type(int fmt) {
  switch (fmt) {
  case JPG:
    return CFSTR("public.jpeg");
  case HEIC:
    return CFSTR("public.heic");
  case TIFF:
    return CFSTR("public.tiff");
  case GIF:
    return CFSTR("com.compuserve.gif");
  case WEBP:
    return CFSTR("org.webmproject.webp");
  case AVIF:
    return CFSTR("public.avif");
  case JXL:
    return CFSTR("public.jpeg-xl");
  case JP2:
  case J2K:
    return CFSTR("public.jpeg-2000");
  case RAW:
    return CFSTR("com.adobe.raw-image");
  default:
    return NULL;
  }
}

unsigned imageio_caps(int write) {
  static atomic_uint read_caps, write_caps;
  atomic_uint *cached = write ? &write_caps : &read_caps;
  unsigned mask = atomic_load(cached);
  if (mask)
    return mask & ALLFMT;
  CFArrayRef ids = write ? CGImageDestinationCopyTypeIdentifiers() : CGImageSourceCopyTypeIdentifiers();
  mask = BIT(NFMT);
  if (ids) {
    for (int fmt = 0; fmt < NFMT; fmt++) {
      CFStringRef type = imageio_type(fmt);
      if (type && CFArrayContainsValue(ids, CFRangeMake(0, CFArrayGetCount(ids)), type))
        mask |= BIT(fmt);
    }
    CFRelease(ids);
  }
  atomic_store(cached, mask);
  return mask & ALLFMT;
}

static int image_property(CFDictionaryRef props, CFStringRef key) {
  CFNumberRef number = CFDictionaryGetValue(props, key);
  int size;
  return number && CFGetTypeID(number) == CFNumberGetTypeID() && CFNumberGetValue(number, kCFNumberIntType, &size)
             ? size
             : 0;
}

static CGImageSourceRef camera_source(CGImageSourceRef src, CFDataRef data) {
  if (!src)
    return NULL;
  CFStringRef type = CGImageSourceGetType(src);
  if (type && CFStringHasSuffix(type, CFSTR("raw-image")))
    return src;
  // Unlike file URLs, byte streams have no extension to distinguish a camera TIFF.
  CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src, 0, NULL);
  CFDictionaryRef tiff = props ? CFDictionaryGetValue(props, kCGImagePropertyTIFFDictionary) : NULL;
  CFStringRef make = tiff ? CFDictionaryGetValue(tiff, kCGImagePropertyTIFFMake) : NULL;
  const struct {
    CFStringRef make, type;
  } vendors[] = {{CFSTR("Nikon"), CFSTR("com.nikon.raw-image")},
                 {CFSTR("Sony"), CFSTR("com.sony.arw-raw-image")},
                 {CFSTR("Pentax"), CFSTR("com.pentax.raw-image")},
                 {CFSTR("Olympus"), CFSTR("com.olympus.raw-image")},
                 {CFSTR("Panasonic"), CFSTR("com.panasonic.rw2-raw-image")}};
  CFRelease(src);
  src = NULL;
  if (make && CFGetTypeID(make) == CFStringGetTypeID())
    for (size_t i = 0; i < sizeof vendors / sizeof *vendors; i++)
      if (CFStringFind(make, vendors[i].make, kCFCompareCaseInsensitive).location != kCFNotFound) {
        const void *key = kCGImageSourceTypeIdentifierHint, *value = vendors[i].type;
        CFDictionaryRef opts =
            CFDictionaryCreate(NULL, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        src = opts ? CGImageSourceCreateWithData(data, opts) : NULL;
        if (opts)
          CFRelease(opts);
        type = src ? CGImageSourceGetType(src) : NULL;
        if (src && (!type || !CFEqual(type, vendors[i].type))) {
          CFRelease(src);
          src = NULL;
        }
        break;
      }
  if (props)
    CFRelease(props);
  return src;
}

static int iio_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  if (n > LONG_MAX || (fmt == RAW && n > RAW_INPUT_LIMIT))
    return -1;
  CFDataRef data = CFDataCreateWithBytesNoCopy(NULL, d, (CFIndex)n, kCFAllocatorNull);
  CGImageSourceRef src = data ? CGImageSourceCreateWithData(data, NULL) : NULL;
  size_t index = 0;
  if (src && (fmt == HEIC || fmt == AVIF))
    if (__builtin_available(macOS 10.14, *))
      index = CGImageSourceGetPrimaryImageIndex(src);
  if (fmt == RAW)
    src = camera_source(src, data);
  CFDictionaryRef props = src ? CGImageSourceCopyPropertiesAtIndex(src, index, NULL) : NULL;
  int orientation = props && fmt != JPG ? image_property(props, kCGImagePropertyOrientation) : 1;
  CGImageRef ci = NULL;
  if (props) {
    // Some ImageIO releases report a premultiplied AVIF item as opaque.
    int missing_alpha = fmt == AVIF && CFDictionaryGetValue(props, kCGImagePropertyHasAlpha) != kCFBooleanTrue &&
                        bmff_has_premultiplied_item(d, n);
    int w = image_property(props, kCGImagePropertyPixelWidth), h = image_property(props, kCGImagePropertyPixelHeight);
    if (!missing_alpha && img_size_ok(w, h) && (fmt != RAW || (uint64_t)w * h <= RAW_MAX_PIXELS)) {
      const void *keys[] = {kCGImageSourceShouldCache}, *values[] = {kCFBooleanFalse};
      CFDictionaryRef options =
          CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
      if (options) {
        ci = CGImageSourceCreateImageAtIndex(src, index, options);
        CFRelease(options);
      }
    }
    CFRelease(props);
  }
  int r = -1;
  if (ci && CGImageGetWidth(ci) <= INT_MAX && CGImageGetHeight(ci) <= INT_MAX &&
      !img_alloc(o, (int)CGImageGetWidth(ci), (int)CGImageGetHeight(ci))) {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = cs ? CGBitmapContextCreate(o->p, (size_t)o->w, (size_t)o->h, 8, (size_t)o->w * 4, cs,
                                                  kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big)
                          : NULL;
    if (ctx) {
      CGContextSetBlendMode(ctx, kCGBlendModeCopy);
      CGContextDrawImage(ctx, CGRectMake(0, 0, o->w, o->h), ci);
      CGContextRelease(ctx);
      im_unpremultiply(o); // Core Graphics supplies premultiplied RGBA.
      r = im_orient(o, orientation);
      if (r)
        free(o->p);
    } else
      free(o->p);
    if (cs)
      CGColorSpaceRelease(cs);
  }
  if (ci)
    CGImageRelease(ci);
  if (src)
    CFRelease(src);
  if (data)
    CFRelease(data);
  return r;
}

static int iio_enc(const img *im, int fmt, const wopt *o, buf *out) {
  if (fmt == AVIF && o->lossless)
    return -1;
  CFStringRef uti = imageio_type(fmt);
  CFMutableDataRef data = CFDataCreateMutable(NULL, 0);
  CGImageDestinationRef dst = data ? CGImageDestinationCreateWithData(data, uti, 1, NULL) : NULL;
  CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, im->p, (size_t)im->w * im->h * 4, NULL);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGBitmapInfo info = (img_channels(im) % 2 ? kCGImageAlphaNoneSkipLast : kCGImageAlphaLast) | kCGBitmapByteOrder32Big;
  CGImageRef ci = cs && prov ? CGImageCreate((size_t)im->w, (size_t)im->h, 8, 32, (size_t)im->w * 4, cs, info, prov,
                                             NULL, false, kCGRenderingIntentDefault)
                             : NULL;
  float q = o->lossless ? 1.f : (o->q < 0 ? 85 : o->q) / 100.f;
  if (fmt == AVIF && q >= 1.f)
    q = .99f; // ImageIO rejects 1.0 for AVIF.
  CFNumberRef qn = CFNumberCreate(NULL, kCFNumberFloatType, &q);
  const void *k[] = {kCGImageDestinationLossyCompressionQuality}, *v[] = {qn};
  CFDictionaryRef props =
      qn ? CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks) : NULL;
  int r = -1;
  if (dst && ci && props) {
    CGImageDestinationAddImage(dst, ci, props);
    if (CGImageDestinationFinalize(dst))
      buf_put(out, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data)), r = 0;
  }
  if (props)
    CFRelease(props);
  if (qn)
    CFRelease(qn);
  if (cs)
    CGColorSpaceRelease(cs);
  if (prov)
    CGDataProviderRelease(prov);
  if (ci)
    CGImageRelease(ci);
  if (dst)
    CFRelease(dst);
  if (data)
    CFRelease(data);
  return r;
}

const rung rung_imageio = {"imageio",
                           BIT(JPG) | BIT(HEIC) | BIT(TIFF) | BIT(GIF) | BIT(WEBP) | BIT(AVIF) | BIT(JXL) | BIT(JP2) |
                               BIT(J2K) | BIT(RAW),
                           BIT(JPG) | BIT(HEIC) | BIT(TIFF) | BIT(AVIF) | BIT(JP2), iio_dec, iio_enc};
