/*
 *  Compressed CD audio tracks (Ogg Vorbis, MP3, FLAC, WAV/AIFF) for cue sheets,
 *  decoded to 44.1 kHz 16-bit stereo, the format of a raw audio CD sector.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#ifndef DOSBOX_CDROM_AUDIO_H
#define DOSBOX_CDROM_AUDIO_H

#include <stdint.h>
#include <stddef.h>

struct CDAudioStream;

/* Opens filename through the frontend's VFS; the format comes from the file's
   contents, not its name or the cue sheet's type. NULL if it is none of the above. */
CDAudioStream *CDAudio_Open(const char *filename);
void CDAudio_Close(CDAudioStream *stream);

/* Length in 44.1 kHz stereo frames (4 bytes each). */
uint64_t CDAudio_Frames(CDAudioStream *stream);

/* Writes up to frames 44.1 kHz stereo frames starting at frame as little-endian
   16-bit samples, the byte order of CD audio. Returns the number of frames written. */
size_t CDAudio_Read(CDAudioStream *stream, uint64_t frame, uint8_t *out, size_t frames);

#endif
