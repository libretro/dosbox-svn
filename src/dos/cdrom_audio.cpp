/*
 *  Compressed CD audio tracks (Ogg Vorbis, MP3, FLAC, WAV/AIFF) for cue sheets.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  The decoders are dr_wav, dr_mp3, dr_flac (public domain or MIT-0) and
 *  stb_vorbis (public domain or MIT). They stand in for SDL_sound, which the
 *  libretro build does not have, so cue sheets with such tracks did not mount.
 */

#include <string.h>
#include <vector>

#include <streams/file_stream.h>

#include "cdrom_audio.h"

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#define DR_WAV_NO_WCHAR
#include "../../libretro/deps/decoders/dr_wav.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "../../libretro/deps/decoders/dr_mp3.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_WCHAR
#include "../../libretro/deps/decoders/dr_flac.h"

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../../libretro/deps/decoders/stb_vorbis.c"

#define CDAUDIO_RATE 44100

enum CDAudioKind { KIND_WAV, KIND_MP3, KIND_FLAC, KIND_VORBIS };

struct CDAudioStream {
	CDAudioKind kind;
	RFILE *file;              /* WAV, MP3 and FLAC stream from here */
	void *data;               /* Ogg Vorbis is decoded from memory */
	drwav wav;
	drmp3 mp3;
	drflac *flac;
	stb_vorbis *vorbis;
	unsigned channels;
	unsigned rate;
	uint64_t total;           /* source frames */
	uint64_t pos;             /* next source frame the decoder returns */
	/* decoded source frames, as stereo, starting at source frame bufStart;
	   kept so that reading on from where the last read stopped, which with
	   resampling begins one frame before it, needs no seek */
	std::vector<int16_t> buf;
	uint64_t bufStart;
	std::vector<int16_t> tmp;
};

/* the dr_libs I/O callbacks, on a libretro RFILE */

static size_t rfile_read(void *user, void *out, size_t bytes)
{
	int64_t got = filestream_read((RFILE *)user, out, (int64_t)bytes);
	return got < 0 ? 0 : (size_t)got;
}

static int rfile_whence(int origin_set_cur_end)
{
	switch (origin_set_cur_end) {
	case 0:  return RETRO_VFS_SEEK_POSITION_START;
	case 1:  return RETRO_VFS_SEEK_POSITION_CURRENT;
	default: return RETRO_VFS_SEEK_POSITION_END;
	}
}

/* the frontend's seek answers 0 on success, not the new position: only a
   negative value is a failure */
static drwav_bool32 wav_seek(void *user, int offset, drwav_seek_origin origin)
{
	int o = origin == DRWAV_SEEK_SET ? 0 : origin == DRWAV_SEEK_CUR ? 1 : 2;
	return filestream_seek((RFILE *)user, offset, rfile_whence(o)) >= 0;
}

static drwav_bool32 wav_tell(void *user, drwav_int64 *cursor)
{
	int64_t pos = filestream_tell((RFILE *)user);
	if (pos < 0) return DRWAV_FALSE;
	*cursor = pos;
	return DRWAV_TRUE;
}

static drmp3_bool32 mp3_seek(void *user, int offset, drmp3_seek_origin origin)
{
	int o = origin == DRMP3_SEEK_SET ? 0 : origin == DRMP3_SEEK_CUR ? 1 : 2;
	return filestream_seek((RFILE *)user, offset, rfile_whence(o)) >= 0;
}

static drmp3_bool32 mp3_tell(void *user, drmp3_int64 *cursor)
{
	int64_t pos = filestream_tell((RFILE *)user);
	if (pos < 0) return DRMP3_FALSE;
	*cursor = pos;
	return DRMP3_TRUE;
}

static drflac_bool32 flac_seek(void *user, int offset, drflac_seek_origin origin)
{
	int o = origin == DRFLAC_SEEK_SET ? 0 : origin == DRFLAC_SEEK_CUR ? 1 : 2;
	return filestream_seek((RFILE *)user, offset, rfile_whence(o)) >= 0;
}

static drflac_bool32 flac_tell(void *user, drflac_int64 *cursor)
{
	int64_t pos = filestream_tell((RFILE *)user);
	if (pos < 0) return DRFLAC_FALSE;
	*cursor = pos;
	return DRFLAC_TRUE;
}

static bool open_rfile(CDAudioStream *s, const char *filename)
{
	s->file = filestream_open(filename, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
	return s->file != NULL;
}

static void close_decoder(CDAudioStream *s)
{
	switch (s->kind) {
	case KIND_WAV:    drwav_uninit(&s->wav); break;
	case KIND_MP3:    drmp3_uninit(&s->mp3); break;
	case KIND_FLAC:   drflac_close(s->flac); break;
	case KIND_VORBIS: stb_vorbis_close(s->vorbis); break;
	}
}

CDAudioStream *CDAudio_Open(const char *filename)
{
	unsigned char magic[4] = {0};
	RFILE *probe = filestream_open(filename, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
	if (!probe) return NULL;
	filestream_read(probe, magic, sizeof(magic));
	filestream_close(probe);

	CDAudioStream *s = new CDAudioStream();
	bool ok = false;

	if (!memcmp(magic, "OggS", 4)) {
		int64_t len = 0;
		s->kind = KIND_VORBIS;
		if (filestream_read_file(filename, &s->data, &len) && s->data && len > 0 && len <= 0x7fffffff) {
			s->vorbis = stb_vorbis_open_memory((const unsigned char *)s->data, (int)len, NULL, NULL);
			if (s->vorbis) {
				stb_vorbis_info info = stb_vorbis_get_info(s->vorbis);
				s->channels = info.channels;
				s->rate = info.sample_rate;
				s->total = stb_vorbis_stream_length_in_samples(s->vorbis);
				ok = true;
			}
		}
	} else if (!memcmp(magic, "fLaC", 4)) {
		s->kind = KIND_FLAC;
		if (open_rfile(s, filename)) {
			s->flac = drflac_open(rfile_read, flac_seek, flac_tell, s->file, NULL);
			if (s->flac) {
				s->channels = s->flac->channels;
				s->rate = s->flac->sampleRate;
				s->total = s->flac->totalPCMFrameCount;
				ok = true;
			}
		}
	} else if (!memcmp(magic, "RIFF", 4) || !memcmp(magic, "RIFX", 4) || !memcmp(magic, "RF64", 4)
	           || !memcmp(magic, "riff", 4) || !memcmp(magic, "FORM", 4)) {
		s->kind = KIND_WAV;
		if (open_rfile(s, filename) && drwav_init(&s->wav, rfile_read, wav_seek, wav_tell, s->file, NULL)) {
			s->channels = s->wav.channels;
			s->rate = s->wav.sampleRate;
			s->total = s->wav.totalPCMFrameCount;
			ok = true;
		}
	} else {
		/* MP3 has no fixed signature: an ID3 tag or straight frame sync */
		s->kind = KIND_MP3;
		if (open_rfile(s, filename) && drmp3_init(&s->mp3, rfile_read, mp3_seek, mp3_tell, NULL, s->file, NULL)) {
			s->channels = s->mp3.channels;
			s->rate = s->mp3.sampleRate;
			s->total = drmp3_get_pcm_frame_count(&s->mp3);
			if (drmp3_seek_to_pcm_frame(&s->mp3, 0))
				ok = true;
			else
				drmp3_uninit(&s->mp3);
		}
	}

	if (ok && (s->channels == 0 || s->rate == 0 || s->total == 0)) {
		close_decoder(s);
		ok = false;
	}
	if (!ok) {
		if (s->file) filestream_close(s->file);
		free(s->data);
		delete s;
		return NULL;
	}
	s->pos = 0;
	s->bufStart = 0;
	return s;
}

void CDAudio_Close(CDAudioStream *s)
{
	if (!s) return;
	close_decoder(s);
	if (s->file) filestream_close(s->file);
	free(s->data);
	delete s;
}

uint64_t CDAudio_Frames(CDAudioStream *s)
{
	return s->total * CDAUDIO_RATE / s->rate;
}

static bool seek_source(CDAudioStream *s, uint64_t frame)
{
	bool ok = false;
	switch (s->kind) {
	case KIND_WAV:    ok = drwav_seek_to_pcm_frame(&s->wav, frame) != 0; break;
	case KIND_MP3:    ok = drmp3_seek_to_pcm_frame(&s->mp3, frame) != 0; break;
	case KIND_FLAC:   ok = drflac_seek_to_pcm_frame(s->flac, frame) != 0; break;
	case KIND_VORBIS: ok = stb_vorbis_seek(s->vorbis, (unsigned int)frame) != 0; break;
	}
	s->pos = frame;
	return ok;
}

/* Decodes up to frames source frames at s->pos, appended to s->buf as stereo. */
static size_t decode_source(CDAudioStream *s, size_t frames)
{
	size_t got = 0;
	s->tmp.resize(frames * s->channels);
	int16_t *t = &s->tmp[0];
	switch (s->kind) {
	case KIND_WAV:    got = (size_t)drwav_read_pcm_frames_s16(&s->wav, frames, t); break;
	case KIND_MP3:    got = (size_t)drmp3_read_pcm_frames_s16(&s->mp3, frames, t); break;
	case KIND_FLAC:   got = (size_t)drflac_read_pcm_frames_s16(s->flac, frames, t); break;
	case KIND_VORBIS:
		got = (size_t)stb_vorbis_get_samples_short_interleaved(s->vorbis, s->channels, t, (int)(frames * s->channels));
		break;
	}
	size_t at = s->buf.size();
	s->buf.resize(at + got * 2);
	for (size_t i = 0; i < got; i++) {
		int16_t l = t[i * s->channels];
		int16_t r = s->channels > 1 ? t[i * s->channels + 1] : l;
		s->buf[at + i * 2] = l;
		s->buf[at + i * 2 + 1] = r;
	}
	s->pos += got;
	return got;
}

/* Makes s->buf hold the source frames first..last, or as many of them as the file has. */
static void fill_source(CDAudioStream *s, uint64_t first, uint64_t last)
{
	uint64_t have = s->buf.size() / 2;
	if (first < s->bufStart || first > s->bufStart + have) {
		s->buf.clear();
		s->bufStart = first;
		if (s->pos != first && !seek_source(s, first))
			return;
	} else if (first > s->bufStart) {
		s->buf.erase(s->buf.begin(), s->buf.begin() + (size_t)(first - s->bufStart) * 2);
		s->bufStart = first;
	}
	while (s->bufStart + s->buf.size() / 2 <= last && s->pos < s->total) {
		uint64_t want = last + 1 - (s->bufStart + s->buf.size() / 2);
		if (want > 4096) want = 4096;
		if (!decode_source(s, (size_t)want))
			break;
	}
}

size_t CDAudio_Read(CDAudioStream *s, uint64_t frame, uint8_t *out, size_t frames)
{
	uint64_t total = CDAudio_Frames(s);
	if (frame >= total) return 0;
	if (frames > total - frame) frames = (size_t)(total - frame);

	/* output frame n sits at source frame n * rate / 44100; the fraction
	   weighs it between that source frame and the next */
	uint64_t first = frame * s->rate / CDAUDIO_RATE;
	uint64_t last = ((frame + frames - 1) * s->rate) / CDAUDIO_RATE + 1;
	fill_source(s, first, last);

	uint64_t have = s->buf.size() / 2;
	if (!have) return 0;
	size_t i;
	for (i = 0; i < frames; i++) {
		uint64_t num = (frame + i) * s->rate;
		uint64_t idx = num / CDAUDIO_RATE - s->bufStart;
		uint32_t frac = (uint32_t)(num % CDAUDIO_RATE);
		if (idx >= have) break;
		uint64_t nxt = idx + 1 < have ? idx + 1 : idx;
		for (int c = 0; c < 2; c++) {
			int32_t a = s->buf[(size_t)idx * 2 + c];
			int32_t b = s->buf[(size_t)nxt * 2 + c];
			int32_t v = a + (int32_t)(((int64_t)(b - a) * frac) / CDAUDIO_RATE);
			out[i * 4 + c * 2] = (uint8_t)(v & 0xff);
			out[i * 4 + c * 2 + 1] = (uint8_t)((v >> 8) & 0xff);
		}
	}
	return i;
}
