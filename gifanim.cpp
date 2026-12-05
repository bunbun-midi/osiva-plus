/*******************************************************************************
 * gifanim.cpp is part of Osiva.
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
// File: gifanim.cpp
//
// Animated GIF decoder. The whole file is read into memory and indexed
// once; frames are then decoded and composited one at a time, so memory
// use is one canvas (plus one backup canvas for "restore to previous"
// disposal) no matter how many frames the GIF has.
//
// Compositing follows what web browsers do:
//   - the canvas starts transparent
//   - disposal 2 clears the frame's rectangle back to transparent
//   - disposal 3 restores the canvas to how it was before the frame
//   - delays under 20 ms are shown as 100 ms
//   - no NETSCAPE2.0 loop extension means play once; a loop count of 0
//     means loop forever
// Transparent canvas pixels are shown as OSIVA_BG_* (see imgload.h).
//
// Portable C++ (no Win32 calls) so it builds with Visual C++ 6.0 and
// can be tested on other platforms.
//
///////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ll_image.h"
#include "imgload.h"

#define GIF_MAX_DIM    16384
#define GIF_LZW_CODES  4096

typedef struct GIFFRAME_s {
  long desc;           // file offset of the image descriptor (the 0x2C byte)
  int  delay_ms;
  int  disposal;       // 0-1 leave, 2 clear to transparent, 3 restore
  int  transparent;    // transparent color index, or -1
} GIFFRAME;

struct GIFANIM_s {
  unsigned char *data;   // whole file
  long size;

  int width, height;     // logical screen (canvas) size
  unsigned char gct[256 * 3];
  int gct_colors;        // 0 if there is no global color table

  GIFFRAME *frames;
  int nframes;

  int loop_ext;          // 1 if a NETSCAPE2.0 / ANIMEXTS1.0 block exists
  int loop_count;        // from that block; 0 = forever
  int loops_done;
  int next;              // index of the next frame to render

  unsigned int *canvas;  // 0 = transparent, else 0xFF000000 | 0xRRGGBB
  unsigned int *backup;  // canvas copy for disposal 3

  // Decoder work space
  unsigned char *indices;     // one frame's color indices
  unsigned char *lzw_in;      // one frame's LZW stream, sub-blocks joined
  long lzw_in_size;           // bytes used in lzw_in
  long lzw_in_cap;            // bytes allocated for lzw_in
  unsigned short prefix[GIF_LZW_CODES];
  unsigned char  suffix[GIF_LZW_CODES];
  unsigned char  stack[GIF_LZW_CODES + 1];
};

///////////////////////////////////////////////////////////////////////////
// File reading

static unsigned char *read_whole_file (const char *filename, long *size) {
  FILE *fp;
  long sz;
  unsigned char *buf;

  *size = 0;
  fp = fopen (filename, "rb");
  if (!fp)
    return NULL;
  if (fseek (fp, 0, SEEK_END) != 0) {
    fclose (fp);
    return NULL;
  }
  sz = ftell (fp);
  if (sz < 13) {
    fclose (fp);
    return NULL;
  }
  fseek (fp, 0, SEEK_SET);
  buf = (unsigned char *) malloc (sz);
  if (!buf) {
    fclose (fp);
    return NULL;
  }
  if ((long) fread (buf, 1, sz, fp) != sz) {
    free (buf);
    fclose (fp);
    return NULL;
  }
  fclose (fp);
  *size = sz;
  return buf;
}

///////////////////////////////////////////////////////////////////////////
// Skips a chain of data sub-blocks starting at pos.
// Returns the position just past the zero terminator, or -1 if truncated.
// If total is not NULL it receives the number of data bytes.

static long skip_sub_blocks (const unsigned char *d, long size, long pos,
                             long *total) {
  long n = 0;
  for (;;) {
    int len;
    if (pos >= size)
      return -1;
    len = d[pos++];
    if (len == 0)
      break;
    pos += len;
    n += len;
  }
  if (pos > size)
    return -1;
  if (total)
    *total = n;
  return pos;
}

///////////////////////////////////////////////////////////////////////////
// Indexes the file: logical screen, global color table, loop count, and
// the position and control data of every frame.

static int index_gif (GIFANIM *a) {
  const unsigned char *d = a->data;
  long size = a->size;
  long pos;
  int cap = 0;
  int packed;
  int pend_delay = 0, pend_disposal = 0, pend_transparent = -1;

  if (memcmp (d, "GIF87a", 6) != 0 && memcmp (d, "GIF89a", 6) != 0)
    return 1;

  a->width = d[6] | (d[7] << 8);
  a->height = d[8] | (d[9] << 8);
  packed = d[10];
  pos = 13;

  if (packed & 0x80) {
    a->gct_colors = 1 << ((packed & 7) + 1);
    if (pos + 3 * a->gct_colors > size)
      return 1;
    memcpy (a->gct, d + pos, 3 * a->gct_colors);
    pos += 3 * a->gct_colors;
  }

  while (pos < size) {
    int block = d[pos++];

    if (block == 0x3B)                      // trailer
      break;

    if (block == 0x21) {                    // extension
      int label;
      if (pos >= size)
        break;
      label = d[pos++];

      if (label == 0xF9 && pos + 5 < size && d[pos] >= 4) {
        // Graphic control extension: applies to the next image
        int gpacked = d[pos + 1];
        pend_disposal = (gpacked >> 2) & 7;
        pend_delay = d[pos + 2] | (d[pos + 3] << 8);
        pend_transparent = (gpacked & 1) ? d[pos + 4] : -1;
      }
      else if (label == 0xFF && pos + 12 <= size && d[pos] == 11 &&
               (memcmp (d + pos + 1, "NETSCAPE2.0", 11) == 0 ||
                memcmp (d + pos + 1, "ANIMEXTS1.0", 11) == 0)) {
        long sub = pos + 12;
        if (sub + 4 <= size && d[sub] >= 3 && d[sub + 1] == 1) {
          a->loop_ext = 1;
          a->loop_count = d[sub + 2] | (d[sub + 3] << 8);
        }
      }
      pos = skip_sub_blocks (d, size, pos, NULL);
      if (pos < 0)
        break;
      continue;
    }

    if (block == 0x2C) {                    // image descriptor
      long desc = pos - 1;
      long total;
      int ipacked;
      if (pos + 9 > size)
        break;
      ipacked = d[pos + 8];
      pos += 9;
      if (ipacked & 0x80)
        pos += 3 * (1 << ((ipacked & 7) + 1));
      pos += 1;                             // LZW minimum code size
      if (pos > size)
        break;
      pos = skip_sub_blocks (d, size, pos, &total);

      // Keep a frame even if its data is cut short -- what was received
      // still gets drawn, as in a browser

      if (a->nframes == cap) {
        GIFFRAME *grown;
        cap = cap ? cap * 2 : 16;
        grown = (GIFFRAME *) realloc (a->frames, cap * sizeof (GIFFRAME));
        if (!grown)
          return 1;
        a->frames = grown;
      }
      a->frames[a->nframes].desc = desc;
      a->frames[a->nframes].delay_ms =
        (pend_delay < 2) ? 100 : pend_delay * 10;
      a->frames[a->nframes].disposal = pend_disposal;
      a->frames[a->nframes].transparent = pend_transparent;
      a->nframes++;

      pend_delay = 0;
      pend_disposal = 0;
      pend_transparent = -1;

      if (pos < 0)
        break;
      continue;
    }

    break;  // unknown block: treat as the end of the file
  }

  // Some GIFs declare a 0x0 screen; use the first frame's extent
  if (a->nframes > 0 && (a->width == 0 || a->height == 0)) {
    const unsigned char *id = d + a->frames[0].desc + 1;
    a->width = (id[0] | (id[1] << 8)) + (id[4] | (id[5] << 8));
    a->height = (id[2] | (id[3] << 8)) + (id[6] | (id[7] << 8));
  }

  if (a->width <= 0 || a->height <= 0 ||
      a->width > GIF_MAX_DIM || a->height > GIF_MAX_DIM)
    return 1;

  return 0;
}

///////////////////////////////////////////////////////////////////////////
// LZW decode of npix indices from a->lzw_in into a->indices.
// Returns the number of indices produced (fewer on corrupt/short data).

static long lzw_decode (GIFANIM *a, int min_code_size, long npix) {
  const unsigned char *in = a->lzw_in;
  long in_size = a->lzw_in_size;
  unsigned char *out = a->indices;
  long in_pos = 0;
  long out_pos = 0;
  unsigned long bits = 0;
  int nbits = 0;
  int clear, eoi, next, code_size, code_mask;
  int old = -1;
  int first = 0;
  int i;

  if (min_code_size < 1 || min_code_size > 11)
    return 0;

  clear = 1 << min_code_size;
  eoi = clear + 1;
  next = clear + 2;
  code_size = min_code_size + 1;
  code_mask = (1 << code_size) - 1;

  for (i = 0; i < clear && i < GIF_LZW_CODES; i++) {
    a->prefix[i] = 0;
    a->suffix[i] = (unsigned char) i;
  }

  while (out_pos < npix) {
    int code, in_code, sp;

    while (nbits < code_size) {
      if (in_pos >= in_size)
        return out_pos;
      bits |= ((unsigned long) in[in_pos++]) << nbits;
      nbits += 8;
    }
    code = (int) (bits & code_mask);
    bits >>= code_size;
    nbits -= code_size;

    if (code == clear) {
      code_size = min_code_size + 1;
      code_mask = (1 << code_size) - 1;
      next = clear + 2;
      old = -1;
      continue;
    }
    if (code == eoi)
      break;

    if (old == -1) {
      if (code >= clear)
        break;                      // corrupt: first code must be a root
      out[out_pos++] = (unsigned char) code;
      old = first = code;
      continue;
    }

    if (code > next)
      break;                        // corrupt

    in_code = code;
    sp = 0;
    if (code == next) {             // the KwKwK case
      a->stack[sp++] = (unsigned char) first;
      code = old;
    }
    while (code >= clear) {
      if (sp >= GIF_LZW_CODES)
        return out_pos;             // corrupt: cyclic table
      a->stack[sp++] = a->suffix[code];
      code = a->prefix[code];
    }
    first = code;
    a->stack[sp++] = (unsigned char) first;

    while (sp > 0 && out_pos < npix)
      out[out_pos++] = a->stack[--sp];

    if (next < GIF_LZW_CODES) {
      a->prefix[next] = (unsigned short) old;
      a->suffix[next] = (unsigned char) first;
      next++;
      if (next > code_mask && code_size < 12) {
        code_size++;
        code_mask = (1 << code_size) - 1;
      }
    }
    old = in_code;
  }

  return out_pos;
}

///////////////////////////////////////////////////////////////////////////
// Decodes frame f and draws it onto the canvas

static void draw_frame (GIFANIM *a, const GIFFRAME *f) {
  const unsigned char *d = a->data;
  long size = a->size;
  long pos = f->desc + 1;
  int fx, fy, fw, fh, ipacked, interlace;
  const unsigned char *ct;
  int ct_colors;
  int min_code_size;
  long npix, got, total, p, end;
  int row, pass, y, x;
  static const int pass_start[4] = {0, 4, 2, 1};
  static const int pass_step[4] = {8, 8, 4, 2};

  if (pos + 9 > size)
    return;
  fx = d[pos] | (d[pos + 1] << 8);
  fy = d[pos + 2] | (d[pos + 3] << 8);
  fw = d[pos + 4] | (d[pos + 5] << 8);
  fh = d[pos + 6] | (d[pos + 7] << 8);
  ipacked = d[pos + 8];
  interlace = (ipacked & 0x40) != 0;
  pos += 9;

  ct = a->gct;
  ct_colors = a->gct_colors;
  if (ipacked & 0x80) {
    ct_colors = 1 << ((ipacked & 7) + 1);
    if (pos + 3 * ct_colors > size)
      return;
    ct = d + pos;
    pos += 3 * ct_colors;
  }

  if (fw <= 0 || fh <= 0 || pos >= size)
    return;
  min_code_size = d[pos++];

  // Join the data sub-blocks into one buffer

  total = 0;
  for (p = pos; p < size && d[p] != 0; p += d[p] + 1)
    total += d[p];
  if (total + 1 > a->lzw_in_cap) {
    free (a->lzw_in);
    a->lzw_in = (unsigned char *) malloc (total + 1);
    a->lzw_in_cap = a->lzw_in ? total + 1 : 0;
    a->lzw_in_size = 0;
    if (!a->lzw_in)
      return;
  }
  a->lzw_in_size = 0;
  for (p = pos; p < size && d[p] != 0; p += d[p] + 1) {
    long len = d[p];
    end = p + 1 + len;
    if (end > size)
      len = size - (p + 1);
    memcpy (a->lzw_in + a->lzw_in_size, d + p + 1, len);
    a->lzw_in_size += len;
  }

  npix = (long) fw * fh;
  {
    unsigned char *grown = (unsigned char *) realloc (a->indices, npix);
    if (!grown)
      return;
    a->indices = grown;
  }
  got = lzw_decode (a, min_code_size, npix);

  // Draw, clipped to the canvas. Pixels missing from a short stream
  // are left as they were.

  row = 0;
  pass = 0;
  y = 0;
  for (row = 0; row < fh; row++) {
    long src = (long) row * fw;
    int cy;
    unsigned int *dst;

    if (interlace) {
      // Map the row'th stored row to its display row
      if (row == 0) {
        pass = 0;
        y = pass_start[0];
      }
      while (y >= fh && pass < 3) {
        pass++;
        y = pass_start[pass];
      }
      cy = y;
      y += pass_step[pass];
    }
    else {
      cy = row;
    }

    if (src >= got)
      break;
    if (fy + cy < 0 || fy + cy >= a->height || cy >= fh)
      continue;
    dst = a->canvas + (long) (fy + cy) * a->width;

    for (x = 0; x < fw; x++) {
      int idx;
      if (src + x >= got)
        break;
      if (fx + x >= a->width)
        break;
      idx = a->indices[src + x];
      if (idx == f->transparent)
        continue;
      if (idx < ct_colors) {
        const unsigned char *c = ct + 3 * idx;
        dst[fx + x] = 0xFF000000u | ((unsigned int) c[0] << 16) |
                      ((unsigned int) c[1] << 8) | c[2];
      }
      else {
        dst[fx + x] = 0xFF000000u;   // out of range index: black
      }
    }
  }
}

///////////////////////////////////////////////////////////////////////////
// Clears frame f's rectangle on the canvas to transparent

static void clear_frame_rect (GIFANIM *a, const GIFFRAME *f) {
  const unsigned char *id;
  int fx, fy, fw, fh, y, x0, x1;

  if (f->desc + 10 > a->size)
    return;
  id = a->data + f->desc + 1;
  fx = id[0] | (id[1] << 8);
  fy = id[2] | (id[3] << 8);
  fw = id[4] | (id[5] << 8);
  fh = id[6] | (id[7] << 8);
  x0 = fx;
  x1 = fx + fw;
  if (x1 > a->width)
    x1 = a->width;
  if (x0 >= x1)
    return;
  for (y = fy; y < fy + fh && y < a->height; y++)
    memset (a->canvas + (long) y * a->width + x0, 0,
            (x1 - x0) * sizeof (unsigned int));
}

///////////////////////////////////////////////////////////////////////////
// Converts the canvas to a 24-bit LLIMG (BGR, rows long aligned, top down)

static LLIMG *canvas_to_llimg (GIFANIM *a) {
  LLIMG *img;
  long line_bytes;
  int x, y;

  img = llimg_create_base ();
  if (!img)
    return NULL;
  img->width = a->width;
  img->height = a->height;
  img->dib_height = -a->height;
  img->bits_per_pixel = 24;
  line_bytes = 4 * ((3L * a->width + 3) / 4);
  img->data = (unsigned char *) malloc (line_bytes * a->height);
  img->line = (unsigned char **) malloc (a->height * sizeof (unsigned char *));
  if (!img->data || !img->line) {
    llimg_release_llimg (img);
    return NULL;
  }
  for (y = 0; y < a->height; y++) {
    unsigned char *o = img->data + line_bytes * y;
    const unsigned int *s = a->canvas + (long) y * a->width;
    img->line[y] = o;
    for (x = 0; x < a->width; x++) {
      unsigned int c = s[x];
      if (c == 0) {
        o[0] = OSIVA_BG_BLUE;
        o[1] = OSIVA_BG_GREEN;
        o[2] = OSIVA_BG_RED;
      }
      else {
        o[0] = (unsigned char) (c & 0xFF);
        o[1] = (unsigned char) ((c >> 8) & 0xFF);
        o[2] = (unsigned char) ((c >> 16) & 0xFF);
      }
      o += 3;
    }
    // Zero the alignment padding
    for (x = 3 * a->width; x < line_bytes; x++)
      img->line[y][x] = 0;
  }
  return img;
}

///////////////////////////////////////////////////////////////////////////
// Public

GIFANIM *gifanim_open (const char *filename) {
  GIFANIM *a;
  long canvas_bytes;

  // Check the signature first so non-GIF files are not read in full
  {
    unsigned char sig[6];
    FILE *fp = fopen (filename, "rb");
    if (!fp)
      return NULL;
    if (fread (sig, 1, 6, fp) != 6 ||
        (memcmp (sig, "GIF87a", 6) != 0 && memcmp (sig, "GIF89a", 6) != 0)) {
      fclose (fp);
      return NULL;
    }
    fclose (fp);
  }

  a = (GIFANIM *) calloc (1, sizeof (GIFANIM));
  if (!a)
    return NULL;

  a->data = read_whole_file (filename, &a->size);
  if (!a->data || index_gif (a) != 0 || a->nframes < 2) {
    gifanim_close (a);
    return NULL;
  }

  canvas_bytes = (long) a->width * a->height * sizeof (unsigned int);
  a->canvas = (unsigned int *) calloc (1, canvas_bytes);
  a->backup = (unsigned int *) calloc (1, canvas_bytes);
  if (!a->canvas || !a->backup) {
    gifanim_close (a);
    return NULL;
  }
  return a;
}

int gifanim_frame_count (GIFANIM *a) {
  return a ? a->nframes : 0;
}

void gifanim_rewind (GIFANIM *a) {
  if (!a)
    return;
  a->next = 0;
  a->loops_done = 0;
}

LLIMG *gifanim_next_frame (GIFANIM *a, int *delay_ms, int *finished) {
  const GIFFRAME *f;
  int i;

  if (delay_ms)
    *delay_ms = 100;
  if (finished)
    *finished = 0;
  if (!a || a->nframes == 0)
    return NULL;

  i = a->next;
  f = &a->frames[i];

  if (i == 0) {
    memset (a->canvas, 0, (long) a->width * a->height * sizeof (unsigned int));
  }
  else {
    const GIFFRAME *prev = &a->frames[i - 1];
    if (prev->disposal == 2)
      clear_frame_rect (a, prev);
    else if (prev->disposal == 3)
      memcpy (a->canvas, a->backup,
              (long) a->width * a->height * sizeof (unsigned int));
  }

  if (f->disposal == 3)
    memcpy (a->backup, a->canvas,
            (long) a->width * a->height * sizeof (unsigned int));

  draw_frame (a, f);

  if (delay_ms)
    *delay_ms = f->delay_ms;

  a->next = i + 1;
  if (a->next >= a->nframes) {
    a->next = 0;
    a->loops_done++;
    // No loop extension: play once. Loop count n: play n+1 times.
    // Loop count 0: forever.
    if (finished) {
      if (!a->loop_ext)
        *finished = 1;
      else if (a->loop_count > 0 && a->loops_done > a->loop_count)
        *finished = 1;
    }
  }

  return canvas_to_llimg (a);
}

void gifanim_close (GIFANIM *a) {
  if (!a)
    return;
  free (a->data);
  free (a->frames);
  free (a->canvas);
  free (a->backup);
  free (a->indices);
  free (a->lzw_in);
  free (a);
}
