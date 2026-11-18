#define COBJMACROS
#include "im.h"
#include <initguid.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <wincodec.h>
#include <windows.h>

static IWICImagingFactory *factory(int *uninit) {
  IWICImagingFactory *f = NULL;
  HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  *uninit = SUCCEEDED(hr);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE)
    return NULL;
  CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
  return f;
}

unsigned wic_caps(int write) {
  static atomic_uint read_caps, write_caps;
  atomic_uint *cached = write ? &write_caps : &read_caps;
  unsigned mask = atomic_load(cached);
  if (mask)
    return mask & ALLFMT;
  int uninit;
  IWICImagingFactory *f = factory(&uninit);
  mask = BIT(NFMT);
  if (f) {
    const struct {
      const GUID *container;
      int fmt;
    } types[] = {{&GUID_ContainerFormatJpeg, JPG},
                 {&GUID_ContainerFormatTiff, TIFF},
                 {&GUID_ContainerFormatGif, GIF},
                 {&GUID_ContainerFormatHeif, HEIC}};
    for (size_t i = 0; i < sizeof types / sizeof *types; i++) {
      if (write && types[i].fmt == GIF)
        continue;
      if (write) {
        IWICBitmapEncoder *enc = NULL;
        if (SUCCEEDED(IWICImagingFactory_CreateEncoder(f, types[i].container, NULL, &enc)) && enc)
          mask |= BIT(types[i].fmt);
        if (enc)
          IWICBitmapEncoder_Release(enc);
      } else {
        IWICBitmapDecoder *dec = NULL;
        if (SUCCEEDED(IWICImagingFactory_CreateDecoder(f, types[i].container, NULL, &dec)) && dec)
          mask |= BIT(types[i].fmt);
        if (dec)
          IWICBitmapDecoder_Release(dec);
      }
    }
    IWICImagingFactory_Release(f);
  }
  if (uninit)
    CoUninitialize();
  atomic_store(cached, mask);
  return mask & ALLFMT;
}

static int wic_size_ok(UINT w, UINT h) {
  return w <= INT_MAX && h <= INT_MAX && (uint64_t)w * h <= UINT_MAX / 4 && img_size_ok((int)w, (int)h);
}

static int wic_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  int uninit;
  IWICImagingFactory *f = factory(&uninit);
  IWICStream *s = NULL;
  IWICBitmapDecoder *dec = NULL;
  IWICBitmapFrameDecode *fr = NULL;
  IWICBitmapSource *cv = NULL;
  UINT w, h;
  int r = -1;
  if (f && n <= 0xffffffffu && SUCCEEDED(IWICImagingFactory_CreateStream(f, &s)) &&
      SUCCEEDED(IWICStream_InitializeFromMemory(s, (BYTE *)d, (DWORD)n)) &&
      SUCCEEDED(
          IWICImagingFactory_CreateDecoderFromStream(f, (IStream *)s, NULL, WICDecodeMetadataCacheOnDemand, &dec)) &&
      SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) && SUCCEEDED(IWICBitmapFrameDecode_GetSize(fr, &w, &h)) &&
      wic_size_ok(w, h) &&
      SUCCEEDED(WICConvertBitmapSource(&GUID_WICPixelFormat32bppRGBA, (IWICBitmapSource *)fr, &cv)) &&
      !img_alloc(o, (int)w, (int)h)) {
    r = SUCCEEDED(IWICBitmapSource_CopyPixels(cv, NULL, w * 4, w * h * 4, o->p)) ? 0 : -1;
    if (!r && fmt == TIFF) {
      IWICMetadataQueryReader *reader = NULL;
      if (SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(fr, &reader))) {
        PROPVARIANT tag = {0};
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(reader, L"/ifd/{ushort=274}", &tag)) &&
            tag.vt == VT_UI2)
          r = im_orient(o, tag.uiVal);
        PropVariantClear(&tag);
        IWICMetadataQueryReader_Release(reader);
      }
    }
    if (r)
      free(o->p);
  }
  if (cv)
    IWICBitmapSource_Release(cv);
  if (fr)
    IWICBitmapFrameDecode_Release(fr);
  if (dec)
    IWICBitmapDecoder_Release(dec);
  if (s)
    IWICStream_Release(s);
  if (f)
    IWICImagingFactory_Release(f);
  if (uninit)
    CoUninitialize();
  return r;
}

static int wic_enc(const img *im, int fmt, const wopt *o, buf *out) {
  if (!wic_size_ok((UINT)im->w, (UINT)im->h))
    return -1;
  int uninit;
  IWICImagingFactory *f = factory(&uninit);
  IStream *st = NULL;
  IWICBitmapEncoder *enc = NULL;
  IWICBitmapFrameEncode *fr = NULL;
  IPropertyBag2 *bag = NULL;
  IWICBitmap *bm = NULL;
  IWICBitmapSource *cv = NULL;
  WICPixelFormatGUID pf = fmt == TIFF ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppRGBA;
  const GUID *container = fmt == JPG    ? &GUID_ContainerFormatJpeg
                          : fmt == HEIC ? &GUID_ContainerFormatHeif
                                        : &GUID_ContainerFormatTiff;
  int r = -1;
  if (f && SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &st)) &&
      SUCCEEDED(IWICImagingFactory_CreateEncoder(f, container, NULL, &enc)) &&
      SUCCEEDED(IWICBitmapEncoder_Initialize(enc, st, WICBitmapEncoderNoCache)) &&
      SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &fr, &bag))) {
    if (bag && fmt != TIFF) {
      PROPBAG2 opt = {0};
      VARIANT v;
      VariantInit(&v);
      opt.pstrName = L"ImageQuality", v.vt = VT_R4, v.fltVal = o->lossless ? 1.f : (o->q < 0 ? 85 : o->q) / 100.f;
      IPropertyBag2_Write(bag, 1, &opt, &v);
    }
    // Convert to the pixel format negotiated by the encoder.
    if (SUCCEEDED(IWICBitmapFrameEncode_Initialize(fr, bag)) &&
        SUCCEEDED(IWICBitmapFrameEncode_SetSize(fr, (UINT)im->w, (UINT)im->h)) &&
        SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(fr, &pf)) &&
        SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(f, (UINT)im->w, (UINT)im->h, &GUID_WICPixelFormat32bppRGBA,
                                                            (UINT)im->w * 4, (UINT)im->w * im->h * 4, im->p, &bm)) &&
        SUCCEEDED(WICConvertBitmapSource(&pf, (IWICBitmapSource *)bm, &cv)) &&
        SUCCEEDED(IWICBitmapFrameEncode_WriteSource(fr, cv, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_Commit(fr)) &&
        SUCCEEDED(IWICBitmapEncoder_Commit(enc))) {
      HGLOBAL hg;
      STATSTG stat;
      if (SUCCEEDED(GetHGlobalFromStream(st, &hg)) && SUCCEEDED(IStream_Stat(st, &stat, STATFLAG_NONAME)) &&
          stat.cbSize.QuadPart <= SIZE_MAX) {
        void *p = GlobalLock(hg);
        if (p)
          buf_put(out, p, (size_t)stat.cbSize.QuadPart), GlobalUnlock(hg), r = 0;
      }
    }
  }
  if (cv)
    IWICBitmapSource_Release(cv);
  if (bm)
    IWICBitmap_Release(bm);
  if (bag)
    IPropertyBag2_Release(bag);
  if (fr)
    IWICBitmapFrameEncode_Release(fr);
  if (enc)
    IWICBitmapEncoder_Release(enc);
  if (st)
    IStream_Release(st);
  if (f)
    IWICImagingFactory_Release(f);
  if (uninit)
    CoUninitialize();
  return r;
}

const rung rung_wic = {"wic", BIT(JPG) | BIT(TIFF) | BIT(GIF) | BIT(HEIC), BIT(JPG) | BIT(TIFF) | BIT(HEIC), wic_dec,
                       wic_enc};
