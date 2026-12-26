// SPDX-License-Identifier: GPL-3.0-or-later
// Finds the rounding steps of an earlier MP3 encode in the values of this one.
// An encoder stores round(x^(3/4) / s) for each spectral line x, with one step s for each band of lines. Most decoders
// remove the encoder's delay, thus a second encoder uses the same blocks and gets the rounded values of the first one. Then
// the stored values of a band are near multiples of c = (old step / new step), with gaps between them. Steps are powers of
// 2^(3/16), thus there are few values of c to try.
#include <math.h>
#include <pthread.h>
#include <string.h>
#include "mp3trace.h"
#define MINIMP3_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "minimp3.h" // public domain, not changed: https://github.com/lieff/minimp3
#pragma GCC diagnostic pop

enum { RATIOS = 31, MAX_WIDTH = 200, MAX_VALUE = 400 };

static double ratio[RATIOS]; // the values of c: 1.7 to 83
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void setup(void) {
  for (int j = 0; j < RATIOS; j++) ratio[j] = exp2(3 * (j + 4) / 16.);
}

// Bits for one value, if the values have a geometric distribution with this mean.
static double value_bits(double mean) {
  return mean > 0 ? log2(1 + mean) + mean * log2(1 + 1 / mean) + mean / (1 + mean) : 0;
}

// Compares two models for the values of one band: geometric, or geometric on multiples of c only.
static void test_band(const int *n, int width, double mean, int max, Steps *out) {
  double plain[MAX_WIDTH], best = -1e9, best_c = 1;
  double zero = 1 / (1 + mean), fall = mean / (1 + mean); // the chance of n is zero * fall^n
  double base = width * log(zero) + width * mean * log(fall), power[MAX_VALUE + 2] = {zero * .04};
  for (int i = 1; i <= max; i++) power[i] = power[i - 1] * fall;
  for (int i = 0; i < width; i++) plain[i] = power[n[i]]; // 4% of the values can be anywhere
  for (int j = 0; j < RATIOS && ratio[j] <= max * 1.1; j++) {
    double c = ratio[j], up = 1 / c, m = mean * up, product = 1, sum = 0;
    power[0] = 1 / (1 + m);
    fall = m / (1 + m);
    for (int k = 1; k <= max * up + 1; k++) power[k] = power[k - 1] * fall;
    for (int i = 0; i < width; i++) {
      int k = n[i] * up + .5, off = abs(n[i] - (int)(c * k + .4054)); // LAME's rounding
      double share = off == 0 ? .86 : off == 1 && k ? .05 : 0;
      product *= share * power[k] + plain[i];
      if (product < 1e-150) { // one logarithm for many values
        sum += log(product);
        product = 1;
      }
    }
    sum += log(product);
    if (sum > best) {
      best = sum;
      best_c = c;
    }
  }
  out->bands++;
  if (best - base - log(RATIOS) < 2) return;
  out->hits++;
  out->bits_now += width * value_bits(mean);
  out->bits_before += width * value_bits(mean / best_c);
}

static void test_granule(const float *lines, const float *steps, const L3_gr_info_t *g, Steps *out) {
  if (g->n_short_sfb) return; // short blocks have too few lines for each step
  for (int b = 0; b < 21; b++) {
    int n[MAX_WIDTH], width = g->sfbtab[b], sum = 0, max = 0, active = 0;
    for (int i = 0; i < width; i++) {
      double root = sqrt(fabs(lines[i]) / steps[b]), v = root * sqrt(root); // the power 3/4
      n[i] = v < 9000 ? lrint(v) : 9000;
      sum += n[i];
      active += n[i] > 0;
      if (n[i] > max) max = n[i];
    }
    lines += width;
    if (active >= 5 && sum >= 1.5 * width && max <= MAX_VALUE) test_band(n, width, (double)sum / width, max, out);
  }
}

void steps_frame(StepReader *r, const unsigned char *frame, int length, int test, Steps *out) {
  _Static_assert(sizeof(mp3dec_t) <= sizeof r->state, "StepReader is too small");
  mp3dec_t *h = (mp3dec_t *)r->state;
  mp3dec_scratch_t s;
  bs_t bs;
  int channels = HDR_IS_MONO(frame) ? 1 : 2, granules = HDR_TEST_MPEG1(frame) ? 2 : 1;
  pthread_once(&once, setup);
  memcpy(h->header, frame, 4);
  bs_init(&bs, frame + 4, length - 4);
  if (HDR_IS_CRC(frame)) get_bits(&bs, 16);
  int back = L3_read_side_info(&bs, s.gr_info, frame);
  if (back < 0 || bs.pos > bs.limit) {
    h->reserv = 0;
    return;
  }
  int complete = L3_restore_reservoir(h, &bs, &s, back);
  for (int g = 0; complete && g < granules; g++)
    for (int ch = 0; ch < channels; ch++) {
      const L3_gr_info_t *info = &s.gr_info[g * channels + ch];
      int end = s.bs.pos + info->part_23_length;
      if (test && end <= s.bs.limit) {
        memset(s.grbuf[ch], 0, sizeof s.grbuf[ch]);
        L3_decode_scalefactors(h->header, s.ist_pos[ch], &s.bs, info, s.scf, ch);
        L3_huffman(s.grbuf[ch], &s.bs, info, s.scf, end);
        test_granule(s.grbuf[ch], s.scf, info, out);
      }
      s.bs.pos = end;
    }
  if (s.bs.pos > s.bs.limit) s.bs.pos = s.bs.limit;
  L3_save_reservoir(h, &s);
}
