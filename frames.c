// SPDX-License-Identifier: GPL-3.0-or-later
// Reads all frames of an MP3 file: the frame headers and the side information. It also sends the frames to the search for
// old rounding steps.
#include <string.h>
#include "mp3trace.h"

typedef struct {
  int mpeg, rate, kbps, channels, length, samples;
  int side_at, side_info; // position and size of the side information
} Frame;

static int parse(const unsigned char *p, size_t left, Frame *f) {
  static const short KBPS[2][15] = {{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
                                    {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};
  static const int RATE[3] = {44100, 48000, 32000};
  if (left < 4 || p[0] != 0xFF || (p[1] & 0xE6) != 0xE2) return 0; // sync, and layer III
  int version = p[1] >> 3 & 3, b = p[2] >> 4, r = p[2] >> 2 & 3;
  if (version == 1 || b == 0 || b == 15 || r == 3) return 0;
  int low = version != 3;
  f->mpeg = version == 3 ? 1 : version == 2 ? 2 : 25;
  f->rate = RATE[r] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
  f->kbps = KBPS[low][b];
  f->channels = p[3] >> 6 == 3 ? 1 : 2;
  f->samples = low ? 576 : 1152;
  f->length = f->samples / 8 * 1000 * f->kbps / f->rate + (p[2] >> 1 & 1);
  f->side_at = p[1] & 1 ? 4 : 6; // a checksum can follow the header
  f->side_info = low ? (f->channels == 1 ? 9 : 17) : (f->channels == 1 ? 17 : 32);
  return 1;
}

enum { STEP_FRAMES = 1000 }; // frames to examine, evenly spread

static int same_stream(const Frame *a, const Frame *b) { return a->mpeg == b->mpeg && a->rate == b->rate; }

// Do this many frames follow each other from here? The end of the data is a good end too.
static int chain(const unsigned char *p, size_t left, int count, const Frame *like) {
  Frame first, f;
  for (int i = 0; i < count; i++) {
    if (i && !left) return 1;
    if (!parse(p, left, &f) || (size_t)f.length > left) return 0;
    if (!i) first = f;
    if (!same_stream(like ? like : &first, &f)) return 0;
    p += f.length;
    left -= f.length;
  }
  return 1;
}

static int bits(const unsigned char *p, int at, int count) {
  int v = 0;
  for (; count--; at++) v = v << 1 | (p[at >> 3] >> (7 - (at & 7)) & 1);
  return v;
}

// The audio data of this frame in bits. back: how many bytes of it are in the frames before.
static int side_info(const unsigned char *p, const Frame *f, int *back) {
  int one = f->mpeg == 1, stereo = f->channels == 2, sum = 0;
  int at = one ? (stereo ? 20 : 18) : (stereo ? 10 : 9), parts = f->channels * (one ? 2 : 1);
  *back = bits(p, 0, one ? 9 : 8);
  for (int i = 0; i < parts; i++) sum += bits(p, at + i * (one ? 59 : 63), 12);
  return sum;
}

const char *mp3_read(const unsigned char *data, size_t size, Mp3File *out) {
  Frame f, first;
  memset(out, 0, sizeof *out);
  size_t at = tags_start(data, size, &out->tags);
  size = tags_end(data, size);
  size_t limit = at + (1 << 20);
  while (at < size && at < limit && !chain(data + at, size - at, 4, 0)) at++;
  if (at >= size || at >= limit) return "this is not an MP3 file";
  parse(data + at, size - at, &first);
  // LAME puts its header at the same place with and without a checksum.
  header_read(data + at, first.length, first.side_info, size - at - first.length, &out->header);
  if (out->header.present) at += first.length;
  out->start = at;
  out->end = size;
  out->rate = first.rate;
  out->mpeg = first.mpeg;
  double kbps = 0, used = 0;
  StepReader reader = {0};
  long expected = (size - at) / first.length, every = expected / STEP_FRAMES + 1;
  long stored = 0; // audio bytes in the frames until now: a later frame can use them
  int resumed = 0; // after a gap, it is normal that data is missing
  while (at < size) {
    const unsigned char *p = data + at;
    if (!parse(p, size - at, &f) || !same_stream(&first, &f)) {
      size_t next = at + 1;
      while (next < size && !chain(data + next, size - next, 3, &first)) next++;
      if (next >= size) break; // only junk remains
      out->gaps++;
      out->junk += next - at;
      at = next;
      stored = 0;
      resumed = 1;
      continue;
    }
    if ((size_t)f.length > size - at) {
      out->truncated = 1;
      break;
    }
    int back, sum = side_info(p + f.side_at, &f, &back);
    if (back > stored) {
      if (!out->frames) out->cut_start = 1;
      else if (!resumed && !(out->cut_start && out->frames < 10)) out->lost++;
    } else resumed = 0;
    stored += f.length - f.side_at - f.side_info;
    if (!out->frames || f.kbps < out->kbps_min) out->kbps_min = f.kbps;
    if (f.kbps > out->kbps_max) out->kbps_max = f.kbps;
    if (f.channels > out->channels) out->channels = f.channels;
    steps_frame(&reader, p, f.length, out->frames % every == 0, &out->steps);
    out->frames++;
    kbps += f.kbps;
    used += sum + 8 * (f.side_at + f.side_info);
    at += f.length;
  }
  if (!out->frames) return "the file contains no audio frames";
  out->seconds = (double)out->frames * first.samples / first.rate;
  out->kbps = kbps / out->frames;
  out->used_kbps = used / out->seconds / 1000;
  return 0;
}
