/*******************************************************************************
 * imgload.h is part of Osiva.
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
// File: imgload.h
//
// Declarations for the image decoders added alongside the original
// JPEG (readjpeg.c) and still GIF (readgif.cpp) readers.
//
//   gifanim.cpp - animated GIF, decoded one composited frame at a time
//   readwic.cpp - everything Windows itself can decode through the
//                 Windows Imaging Component (WIC): PNG, BMP, TIFF, ICO,
//                 WebP, HEIC/HEIF, AVIF, JPEG-XR, DDS, and any other
//                 codec installed on the machine.
//
// Synopsis:
//
//   #include <stdlib.h>
//   #include <string.h>
//   #include "ll_image.h"
//   #include "imgload.h"
//
///////////////////////////////////////////////////////////////////////////

#ifndef IMGLOAD_H
#define IMGLOAD_H

// The color shown behind transparent pixels (PNG/WebP/ICO alpha, and the
// transparent parts of animated GIFs). The display pipeline is 24-bit, so
// transparency is flattened onto this color when the image is read.

#define OSIVA_BG_RED   255
#define OSIVA_BG_GREEN 255
#define OSIVA_BG_BLUE  255

///////////////////////////////////////////////////////////////////////////
// Animated GIF

typedef struct GIFANIM_s GIFANIM;

// Opens a GIF file for animation. Returns NULL if the file is not a GIF,
// cannot be read, or has fewer than two frames (still GIFs keep using the
// original 8-bit reader in readgif.cpp).
GIFANIM *gifanim_open (const char *filename);

// Number of frames found in the file.
int gifanim_frame_count (GIFANIM *anim);

// Composites the next frame and returns it as a new 24-bit LLIMG at the
// GIF's full canvas size. The caller owns the LLIMG.
// *delay_ms receives how long the frame should be shown.
// *finished is set to 1 when this is the final frame of the final loop
// (GIFs without a loop extension play once, as in web browsers).
// Returns NULL only if memory runs out.
LLIMG *gifanim_next_frame (GIFANIM *anim, int *delay_ms, int *finished);

// Rewinds to the first frame and resets the loop counter.
void gifanim_rewind (GIFANIM *anim);

void gifanim_close (GIFANIM *anim);

///////////////////////////////////////////////////////////////////////////
// Windows Imaging Component

// Decodes any format that has a WIC codec installed. Multi-frame files
// show their first frame, except icons, which show their largest size.
// Returns a new 24-bit LLIMG, or NULL if no codec could read the file.
// Requires COM to be initialized on the calling thread (Osiva calls
// OleInitialize in WinMain).
LLIMG *read_wic_file (const char *filename);

#endif
