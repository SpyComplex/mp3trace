// SPDX-License-Identifier: GPL-3.0-or-later
// Compares what the file says about itself with what it is.
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codectrace.h"
#include "mp3trace.h"

__attribute__((format(printf, 3, 4))) static void add(Findings *f, int kind, const char *format, ...) {
  if (f->count == sizeof f->item / sizeof *f->item) return;
  va_list args;
  va_start(args, format);
  vsnprintf(f->item[f->count].text, sizeof f->item->text, format, args);
  va_end(args);
  f->item[f->count++].kind = kind;
  if (kind > f->worst) f->worst = kind;
}

static int vbr_level(const Header *h) { // 0..9, or -1
  return h->method == METHOD_VBR && h->preset >= 410 && h->preset <= 500 ? (500 - h->preset) / 10 : -1;
}

void mp3_settings(const Header *h, char *text, size_t size) {
  char how[24] = "";
  if (vbr_level(h) >= 0) snprintf(how, sizeof how, ", V%d", vbr_level(h));
  else if (h->method == METHOD_ABR && h->preset >= 8 && h->preset <= 320) snprintf(how, sizeof how, ", ABR %d", h->preset);
  if (!strncmp(h->encoder, "LAME", 4)) snprintf(text, size, "LAME %s%s", h->encoder + 4, how);
  else snprintf(text, size, "%s%s", h->encoder, how);
}

static int find(const char *text, const char *pattern, int group) { // the number in this group, or -1
  regex_t re;
  regmatch_t m[4];
  int v = -1;
  if (regcomp(&re, pattern, REG_EXTENDED | REG_ICASE)) return -1;
  if (!regexec(&re, text, 4, m, 0)) v = atoi(text + m[group].rm_so);
  regfree(&re);
  return v;
}

double mp3_steps_pct(const Mp3File *f) { return f->steps.bands >= 500 ? 100. * f->steps.hits / f->steps.bands : 0; }

double mp3_kbps_before(const Mp3File *f) {
  return mp3_steps_pct(f) >= STEPS_THRESHOLD ? f->used_kbps * f->steps.bits_before / f->steps.bits_now : 0;
}

static void compare_header(const Mp3File *f, Findings *out) {
  const Header *h = &f->header;
  int cbr = f->kbps_min == f->kbps_max;
  if (h->frames >= 0 && f->frames < h->frames - 1)
    add(out, DAMAGED, "%ld of %ld frames are missing", h->frames - f->frames, h->frames);
  if (h->frames >= 0 && f->frames > h->frames + 1)
    add(out, WRONG_LABEL, "the header says %ld frames, the file has %ld", h->frames, f->frames);
  if (h->info && !cbr)
    add(out, WRONG_LABEL, "the header says CBR, the frames are %d to %d kbit/s", f->kbps_min, f->kbps_max);
  if (!h->lame) return;
  if (h->method == METHOD_CBR && !h->info && !cbr) add(out, WRONG_LABEL, "the header says CBR, the frames are VBR");
  if (h->method == METHOD_CBR && cbr) {
    int claim = h->preset >= 8 && h->preset <= 320 ? h->preset : h->kbps < 255 ? h->kbps : 0;
    if (claim && claim != f->kbps_min)
      add(out, WRONG_LABEL, "the header says %d kbit/s, the frames are %d kbit/s", claim, f->kbps_min);
    else if (h->kbps == 255 && f->kbps_min < 255)
      add(out, WRONG_LABEL, "the header says 256 kbit/s or more, the frames are %d kbit/s", f->kbps_min);
  }
  // Constant frames can come from a VBR encoder only at its lowest bitrate (silence) or its highest.
  if (h->method >= METHOD_ABR && cbr && f->kbps_min > 32 && f->kbps_min != h->kbps && f->kbps_min < 320 && f->frames > 40)
    add(out, WRONG_LABEL, "the header says %s, the frames are %d kbit/s CBR", h->method == METHOD_VBR ? "VBR" : "ABR",
        f->kbps_min);
  if (strncmp(h->encoder, "LAME", 4) || !h->checksums) return; // others do not always fill them in
  if (!h->header_crc_ok) add(out, WRONG_LABEL, "the header was changed: its checksum is wrong");
  else if (!h->music_crc_ok && f->frames >= h->frames - 1 && !f->gaps && !f->truncated)
    add(out, NOTE, "the audio data was changed after the encoder wrote it");
}

static void compare_tags(const Mp3File *f, Findings *out) {
  int cbr = f->kbps_min == f->kbps_max;
  for (int i = 0; i < f->tags.count; i++) {
    const char *t = f->tags.text[i];
    int kbps = find(t, "(^|[^0-9.])([0-9]{2,3}) ?k(bps|bit|b/s)", 2), level = find(t, "(^| )-V ?([0-9])", 2);
    if (kbps < 0) kbps = find(t, "lame.* -b ?([0-9]{2,3})", 1);
    if (kbps >= 32 && level < 0 && (f->kbps < .9 * kbps || (cbr && f->kbps > 1.1 * kbps)))
      add(out, WRONG_LABEL, "a tag says %d kbit/s, the frames are %.0f kbit/s", kbps, f->kbps);
    if (level < 0) continue;
    int real = vbr_level(&f->header);
    if (real >= 0 && real != level) add(out, WRONG_LABEL, "a tag says V%d, the header says V%d", level, real);
    else if (cbr && f->kbps_min > 32 && f->frames > 40)
      add(out, WRONG_LABEL, "a tag says V%d, the frames are %d kbit/s CBR", level, f->kbps_min);
  }
}

void mp3_compare(const Mp3File *f, Findings *out) {
  memset(out, 0, sizeof *out);
  if (mp3_steps_pct(f) >= STEPS_THRESHOLD)
    add(out, RE_ENCODED, "%.0f kbit/s now, but it was an MP3 with about %.0f kbit/s before", f->kbps, mp3_kbps_before(f));
  else if (f->deep.moved >= LOSSY_THRESHOLD) add(out, RE_ENCODED, "%.0f kbit/s now, but it was an MP3 before", f->kbps);
  if (f->deep.codec) add(out, RE_ENCODED, "the audio was in %s format before (%d Hz)", f->deep.codec, f->deep.rate);
  compare_header(f, out);
  compare_tags(f, out);
  if (f->gaps) add(out, DAMAGED, "%ld bytes in %d place%s are not MP3 frames", f->junk, f->gaps, f->gaps == 1 ? "" : "s");
  if (f->lost) add(out, DAMAGED, "%d frames need data that is not in the file", f->lost);
  if (f->truncated && !(f->header.frames >= 0 && f->frames < f->header.frames - 1))
    add(out, NOTE, "the last frame is not complete");
  if (f->cut_start) add(out, NOTE, "the start was cut off");
}
