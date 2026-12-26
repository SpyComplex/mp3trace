// SPDX-License-Identifier: GPL-3.0-or-later
// Decodes the audio and searches it for an earlier codec with the grid search of codectrace. The MP3 grid of the file itself
// is always there, so only other codecs, other sample rates and a second MP3 grid are of interest.
#include <stdlib.h>
#include <string.h>
#include "codectrace.h"
#include "minimp3.h"
#include "mp3trace.h"

static float *decode(const unsigned char *data, const Mp3File *f, long *frames) { // stereo
  size_t at = f->start;
  long size = f->mpeg == 1 ? 1152 : 576, room = (f->frames + 16) * size;
  float *pcm = malloc(room * 2 * sizeof *pcm), block[MINIMP3_MAX_SAMPLES_PER_FRAME];
  mp3dec_t decoder;
  mp3dec_frame_info_t info;
  *frames = 0;
  if (!pcm) return 0;
  mp3dec_init(&decoder);
  while (at < f->end && *frames + size <= room) {
    int left = f->end - at < 1 << 20 ? f->end - at : 1 << 20;
    int got = mp3dec_decode_frame(&decoder, data + at, left, block, &info);
    if (!info.frame_bytes) break;
    at += info.frame_bytes;
    if (!info.hz) continue;
    if (!got) memset(block, 0, sizeof block); // a frame without its data: silence keeps the blocks at their positions
    for (long i = 0; i < size; i++) {
      pcm[2 * (*frames + i)] = block[i * info.channels];
      pcm[2 * (*frames + i) + 1] = block[i * info.channels + info.channels - 1];
    }
    *frames += size;
  }
  return pcm;
}

// The decoder and the encoder add this many samples at the start. Without them, the blocks of an earlier codec are at their
// usual positions, also after a change of the sample rate. LAME's usual delay is 576.
static long start_delay(const Header *h) { return 529 + (h->lame && h->delay ? h->delay : 576); }

int mp3_deep(const unsigned char *data, int threads, Mp3File *f) {
  Deep *d = &f->deep;
  LossyReport r;
  long frames;
  if (f->rate < 44100 || f->seconds < 10) {
    d->state = -1;
    return 0;
  }
  float *pcm = decode(data, f, &frames);
  if (!pcm) return -1;
  long skip = start_delay(&f->header);
  if (skip > frames) skip = frames;
  d->state = lossy_analyze_all(pcm + 2 * skip, frames - skip, f->rate, threads, &r) ? -1 : 1;
  free(pcm);
  if (d->state < 0) return 0;
  for (int i = 0; i < r.nhits; i++) { // the best hits first
    const LossyHit *h = &r.hits[i];
    int own = !strcmp(h->codec, "MP3") && h->rate == f->rate;
    if (own) d->moved = h->second;
    else if (!d->codec && lossy_hit(h)) {
      d->codec = h->codec;
      d->rate = h->rate;
      d->score = h->score;
    } else if (!d->codec && h->score > d->score) d->score = h->score;
  }
  return 0;
}
