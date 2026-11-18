#include "im.h"
#if defined(HAVE_RSVG) || defined(HAVE_POPPLER)
#include <cairo.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RENDER_DPI 96.

typedef int (*paint_fn)(cairo_t *cr, void *source, double width, double height);

static int rasterize(img *o, double dw, double dh, int opaque, paint_fn paint, void *source) {
  if (!isfinite(dw) || !isfinite(dh) || dw <= 0 || dh <= 0 || dw > 8192 || dh > 8192)
    return -1;
  int w = (int)ceil(dw), h = (int)ceil(dh);
  int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w);
  img out = {0};
  if ((uint64_t)w * h > 16000000 || stride != 4 * w || img_alloc(&out, w, h))
    return -1;
  memset(out.p, opaque ? 255 : 0, (size_t)stride * h);
  cairo_surface_t *surface = cairo_image_surface_create_for_data(out.p, CAIRO_FORMAT_ARGB32, w, h, stride);
  cairo_t *cr = cairo_create(surface);
  int ok =
      cairo_status(cr) == CAIRO_STATUS_SUCCESS && paint(cr, source, dw, dh) && cairo_status(cr) == CAIRO_STATUS_SUCCESS;
  cairo_surface_flush(surface);
  ok = ok && cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS;
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  if (!ok) {
    free(out.p);
    return -1;
  }
  for (uint8_t *p = out.p, *end = p + (size_t)stride * h; p < end; p += 4) {
    uint32_t argb;
    memcpy(&argb, p, sizeof argb);
    p[0] = (uint8_t)(argb >> 16), p[1] = (uint8_t)(argb >> 8), p[2] = (uint8_t)argb, p[3] = (uint8_t)(argb >> 24);
  }
  if (!opaque)
    im_unpremultiply(&out);
  *o = out;
  return 0;
}
#endif

#ifdef HAVE_RSVG
#include <librsvg/rsvg.h>

static int svg_paint(cairo_t *cr, void *handle, double w, double h) {
  RsvgRectangle viewport = {0, 0, w, h};
  return rsvg_handle_render_document(handle, cr, &viewport, NULL);
}

static double svg_pixels(RsvgLength size) {
  static const double scale[] = {
      [RSVG_UNIT_PX] = 1,
      [RSVG_UNIT_IN] = RENDER_DPI,
      [RSVG_UNIT_CM] = RENDER_DPI / 2.54,
      [RSVG_UNIT_MM] = RENDER_DPI / 25.4,
      [RSVG_UNIT_PT] = RENDER_DPI / 72,
      [RSVG_UNIT_PC] = RENDER_DPI / 6,
  };
  if ((unsigned)size.unit < sizeof scale / sizeof *scale && scale[size.unit])
    return size.length * scale[size.unit];
  return NAN;
}

static int svg_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  if (n > SVG_INPUT_LIMIT || !n)
    return -1;
  // Omitting the base URI blocks external references while preserving librsvg limits on embedded images.
  RsvgHandle *h = rsvg_handle_new_from_data(d, n, NULL);
  if (!h)
    return -1;
  rsvg_handle_set_dpi(h, RENDER_DPI);
  double dw = 0, dh = 0;
  int r = -1;
  if (!rsvg_handle_get_intrinsic_size_in_pixels(h, &dw, &dh)) {
    gboolean has_width, has_height, has_viewbox;
    RsvgLength width, height;
    RsvgRectangle viewbox;
    rsvg_handle_get_intrinsic_dimensions(h, &has_width, &width, &has_height, &height, &has_viewbox, &viewbox);
    if (!has_viewbox || !isfinite(viewbox.width) || !isfinite(viewbox.height) || viewbox.width <= 0 ||
        viewbox.height <= 0)
      goto done;
    dw = has_width ? svg_pixels(width) : NAN;
    dh = has_height ? svg_pixels(height) : NAN;
    if (isnan(dw) && isnan(dh))
      dw = viewbox.width, dh = viewbox.height;
    else if (isnan(dw))
      dw = dh * (viewbox.width / viewbox.height);
    else if (isnan(dh))
      dh = dw * (viewbox.height / viewbox.width);
  }
  r = rasterize(o, dw, dh, 0, svg_paint, h);
done:
  g_object_unref(h);
  return r;
}
const rung rung_svg = {"librsvg", BIT(SVG), 0, svg_dec, NULL};
#endif

#ifdef HAVE_POPPLER
#include <poppler.h>

static int pdf_paint(cairo_t *cr, void *page, double w, double h) {
  (void)w, (void)h;
  cairo_scale(cr, RENDER_DPI / 72., RENDER_DPI / 72.);
  poppler_page_render(page, cr);
  return 1;
}

static int pdf_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  if (!n || n > PDF_INPUT_LIMIT)
    return -1;
  GBytes *bytes = g_bytes_new_static(d, n);
  PopplerDocument *doc = poppler_document_new_from_bytes(bytes, NULL, NULL);
  g_bytes_unref(bytes);
  if (!doc)
    return -1;
  PopplerPage *page = poppler_document_get_page(doc, 0);
  int r = -1;
  if (page) {
    double w, h;
    poppler_page_get_size(page, &w, &h);
    r = rasterize(o, w * (RENDER_DPI / 72.), h * (RENDER_DPI / 72.), 1, pdf_paint, page);
    g_object_unref(page);
  }
  g_object_unref(doc);
  return r;
}
const rung rung_pdf = {"poppler", BIT(PDF), 0, pdf_dec, NULL};
#endif
