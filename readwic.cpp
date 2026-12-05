/*******************************************************************************
 * readwic.cpp is part of Osiva.
 *
 * Osiva is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option) any later
 * version.
 *
 * Osiva is distributed in the hope that it will be useful, but WITHOUT ANY
 * WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * Osiva.  If not, see <http://www.gnu.org/licenses/>.
 ******************************************************************************/

///////////////////////////////////////////////////////////////////////////
//
// File: readwic.cpp
//
// Reads images through the Windows Imaging Component (WIC), which is the
// codec system Windows itself uses (Photos, Explorer thumbnails).
//
// Built in to every Windows since XP SP3 / Vista:
//   PNG, BMP, TIFF, ICO, JPEG, GIF, JPEG-XR (HD Photo), DDS (Win 8+)
// Added by optional Windows codecs (Microsoft Store extensions; WebP
// needs Windows 10 1809 or later and is already present on most
// Windows 10 and 11 PCs):
//   WebP  - "Webp Image Extensions"
//   HEIC  - "HEIF Image Extensions" (+ "HEVC Video Extensions")
//   AVIF  - "AV1 Video Extension"
//   Camera RAW formats - "Raw Image Extension"
// Any other WIC codec installed on the machine works automatically.
//
// Visual C++ 6.0 predates wincodec.h, so the few WIC interfaces used here
// are declared below by hand. Only the vtable slots up to the last method
// called need to be declared, and they must be in the SDK's order.
//
// Alpha is flattened onto OSIVA_BG_* because the rest of Osiva works on
// 8-bit palette and 24-bit images.
//
///////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <objbase.h>

#include "ll_image.h"
#include "imgload.h"

///////////////////////////////////////////////////////////////////////////
// GUIDs (values from wincodec.h)

static const GUID OWIC_CLSID_ImagingFactory =
  {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const GUID OWIC_IID_ImagingFactory =
  {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
static const GUID OWIC_PixelFormat32bppBGRA =
  {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};
static const GUID OWIC_ContainerFormatIco =
  {0xa3a860c4, 0x338f, 0x4c17, {0x91, 0x9a, 0xfb, 0xa4, 0xb5, 0x62, 0x8f, 0x21}};

///////////////////////////////////////////////////////////////////////////
// Interfaces (names prefixed so they never clash with a newer SDK's)

typedef struct OWICRect_s { INT X, Y, Width, Height; } OWICRect;

// Enum values from wincodec.h
#define OWIC_DecodeMetadataCacheOnDemand 0
#define OWIC_BitmapDitherTypeNone        0
#define OWIC_BitmapPaletteTypeCustom     0

struct OWICBitmapSource : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetSize (UINT *width, UINT *height) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetPixelFormat (GUID *format) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetResolution (double *dpix,
                                                   double *dpiy) = 0;
  virtual HRESULT STDMETHODCALLTYPE CopyPalette (IUnknown *palette) = 0;
  virtual HRESULT STDMETHODCALLTYPE CopyPixels (const OWICRect *rect,
                                                UINT stride,
                                                UINT buffer_size,
                                                BYTE *buffer) = 0;
};

struct OWICBitmapFrameDecode : public OWICBitmapSource {
  // GetMetadataQueryReader, GetColorContexts, GetThumbnail -- unused
};

struct OWICFormatConverter : public OWICBitmapSource {
  virtual HRESULT STDMETHODCALLTYPE Initialize (OWICBitmapSource *source,
                                                const GUID &dst_format,
                                                int dither,
                                                IUnknown *palette,
                                                double alpha_threshold,
                                                int palette_type) = 0;
  virtual HRESULT STDMETHODCALLTYPE CanConvert (const GUID &src_format,
                                                const GUID &dst_format,
                                                BOOL *can_convert) = 0;
};

struct OWICBitmapDecoder : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE QueryCapability (IUnknown *stream,
                                                     DWORD *caps) = 0;
  virtual HRESULT STDMETHODCALLTYPE Initialize (IUnknown *stream,
                                                int options) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetContainerFormat (GUID *format) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDecoderInfo (IUnknown **info) = 0;
  virtual HRESULT STDMETHODCALLTYPE CopyPalette (IUnknown *palette) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetMetadataQueryReader (IUnknown **r) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetPreview (OWICBitmapSource **src) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetColorContexts (UINT count,
                                                      IUnknown **contexts,
                                                      UINT *actual) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetThumbnail (OWICBitmapSource **t) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetFrameCount (UINT *count) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetFrame (UINT index,
                                              OWICBitmapFrameDecode **f) = 0;
};

struct OWICImagingFactory : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE CreateDecoderFromFilename (
    LPCWSTR filename, const GUID *vendor, DWORD access, int options,
    OWICBitmapDecoder **decoder) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateDecoderFromStream_ (void) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateDecoderFromFileHandle_ (void) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateComponentInfo_ (void) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateDecoder_ (void) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateEncoder_ (void) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreatePalette_ (void) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateFormatConverter (
    OWICFormatConverter **converter) = 0;
  // ... further methods unused
};

#define OWIC_RELEASE(p) { if (p) { (p)->Release (); (p) = NULL; } }

///////////////////////////////////////////////////////////////////////////
// Converts a 32bpp BGRA source to a new 24-bit LLIMG, flattening alpha
// onto the background color. Pixels are copied in strips so a large image
// never needs a full size 32-bit buffer.

static LLIMG *source_to_llimg (OWICBitmapSource *src) {
  UINT w = 0, h = 0;
  LLIMG *img = NULL;
  BYTE *strip = NULL;
  long line_bytes;
  UINT strip_rows, y0, y, x;

  if (FAILED (src->GetSize (&w, &h)) || w == 0 || h == 0)
    return NULL;

  // Keep within what a 32-bit process can allocate
  if (w > 65535 || h > 65535 ||
      (double) w * (double) h * 3.0 > 1.5e9)
    return NULL;

  line_bytes = 4 * ((3L * w + 3) / 4);

  img = llimg_create_base ();
  if (!img)
    return NULL;
  img->width = w;
  img->height = h;
  img->dib_height = -(long) h;
  img->bits_per_pixel = 24;
  img->data = (unsigned char *) malloc (line_bytes * h);
  img->line = (unsigned char **) malloc (h * sizeof (unsigned char *));

  strip_rows = (UINT) (4L * 1024 * 1024 / (4L * w));
  if (strip_rows < 1)
    strip_rows = 1;
  if (strip_rows > h)
    strip_rows = h;
  strip = (BYTE *) malloc (4L * w * strip_rows);

  if (!img->data || !img->line || !strip) {
    free (strip);
    llimg_release_llimg (img);
    return NULL;
  }

  for (y = 0; y < h; y++)
    img->line[y] = img->data + line_bytes * y;

  for (y0 = 0; y0 < h; y0 += strip_rows) {
    OWICRect rc;
    UINT rows = strip_rows;
    if (y0 + rows > h)
      rows = h - y0;
    rc.X = 0;
    rc.Y = y0;
    rc.Width = w;
    rc.Height = rows;
    if (FAILED (src->CopyPixels (&rc, 4 * w, 4 * w * rows, strip))) {
      free (strip);
      llimg_release_llimg (img);
      return NULL;
    }
    for (y = 0; y < rows; y++) {
      const BYTE *s = strip + 4L * w * y;
      unsigned char *o = img->line[y0 + y];
      for (x = 0; x < w; x++) {
        unsigned int a = s[3];
        if (a == 255) {
          o[0] = s[0];
          o[1] = s[1];
          o[2] = s[2];
        }
        else {
          unsigned int na = 255 - a;
          o[0] = (unsigned char) ((s[0] * a + OSIVA_BG_BLUE * na + 127) / 255);
          o[1] = (unsigned char) ((s[1] * a + OSIVA_BG_GREEN * na + 127) / 255);
          o[2] = (unsigned char) ((s[2] * a + OSIVA_BG_RED * na + 127) / 255);
        }
        s += 4;
        o += 3;
      }
      for (x = 3 * w; x < (UINT) line_bytes; x++)
        *o++ = 0;
    }
  }

  free (strip);
  return img;
}

///////////////////////////////////////////////////////////////////////////
// Public

LLIMG *read_wic_file (const char *filename) {
  WCHAR wname[MAX_PATH * 2];
  OWICImagingFactory *factory = NULL;
  OWICBitmapDecoder *decoder = NULL;
  OWICBitmapFrameDecode *frame = NULL;
  OWICFormatConverter *converter = NULL;
  LLIMG *img = NULL;
  GUID container;
  UINT frames = 0, pick = 0, i;
  HRESULT hr;
  int com_started = 0;

  if (!filename || !filename[0])
    return NULL;
  if (!MultiByteToWideChar (CP_ACP, 0, filename, -1, wname,
                            sizeof (wname) / sizeof (wname[0])))
    return NULL;

  hr = CoCreateInstance (OWIC_CLSID_ImagingFactory, NULL,
                         CLSCTX_INPROC_SERVER, OWIC_IID_ImagingFactory,
                         (void **) &factory);
  if (hr == CO_E_NOTINITIALIZED) {
    if (SUCCEEDED (CoInitialize (NULL))) {
      com_started = 1;
      hr = CoCreateInstance (OWIC_CLSID_ImagingFactory, NULL,
                             CLSCTX_INPROC_SERVER, OWIC_IID_ImagingFactory,
                             (void **) &factory);
    }
  }
  if (FAILED (hr) || !factory)
    goto done;   // No WIC on this system (pre XP SP3)

  hr = factory->CreateDecoderFromFilename (wname, NULL, GENERIC_READ,
                                           OWIC_DecodeMetadataCacheOnDemand,
                                           &decoder);
  if (FAILED (hr) || !decoder)
    goto done;   // No installed codec recognizes the file

  if (FAILED (decoder->GetFrameCount (&frames)) || frames == 0)
    goto done;

  // Icons hold several sizes; show the biggest. Everything else shows
  // its first frame (first TIFF page, primary HEIF image, ...).

  if (frames > 1 && SUCCEEDED (decoder->GetContainerFormat (&container)) &&
      IsEqualGUID (container, OWIC_ContainerFormatIco)) {
    double best = -1.0;
    for (i = 0; i < frames; i++) {
      OWICBitmapFrameDecode *f = NULL;
      UINT w = 0, h = 0;
      if (SUCCEEDED (decoder->GetFrame (i, &f)) && f) {
        if (SUCCEEDED (f->GetSize (&w, &h)) && (double) w * h > best) {
          best = (double) w * h;
          pick = i;
        }
        OWIC_RELEASE (f);
      }
    }
  }

  if (FAILED (decoder->GetFrame (pick, &frame)) || !frame)
    goto done;

  if (FAILED (factory->CreateFormatConverter (&converter)) || !converter)
    goto done;

  if (FAILED (converter->Initialize (frame, OWIC_PixelFormat32bppBGRA,
                                     OWIC_BitmapDitherTypeNone, NULL, 0.0,
                                     OWIC_BitmapPaletteTypeCustom)))
    goto done;

  img = source_to_llimg (converter);

done:
  OWIC_RELEASE (converter);
  OWIC_RELEASE (frame);
  OWIC_RELEASE (decoder);
  OWIC_RELEASE (factory);
  if (com_started)
    CoUninitialize ();
  return img;
}
