// SPDX-License-Identifier: GPL-3.0-or-later
// Metadata: the ID3v2 tag, the tags at the end of the file, and the Xing/LAME header.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mp3trace.h"

static long be(const unsigned char *p, int bytes) {
  long v = 0;
  while (bytes--) v = v << 8 | *p++;
  return v;
}

static long syncsafe(const unsigned char *p) {
  return (long)(p[0] & 127) << 21 | (p[1] & 127) << 14 | (p[2] & 127) << 7 | (p[3] & 127);
}

// ---- ID3v2 ----

// Settings are ASCII, so other characters become '?', and the separators inside a frame become spaces.
static void add_text(Tags *t, const unsigned char *p, int encoding, int from, long size) {
  if (size < 2 || t->count == sizeof t->text / sizeof *t->text) return;
  int wide = encoding == 1 || encoding == 2, n = 0;
  char *out = t->text[t->count];
  for (long i = from; i < size && n < (int)sizeof *t->text - 1; i++) {
    unsigned char c = p[i];
    if (wide && (c == 0 || c >= 0xFE)) continue;
    if (c == 0) c = ' ';
    out[n++] = c < 32 || c > 126 ? '?' : c;
  }
  out[n] = 0;
  if (n) t->count++;
}

static void read_frames(const unsigned char *p, const unsigned char *end, int version, Tags *t) {
  int head = version == 2 ? 6 : 10;
  while (end - p > head && p[0]) {
    long size = version == 2 ? be(p + 3, 3) : version == 3 ? be(p + 4, 4) : syncsafe(p + 4);
    if (size > end - p - head) return;
    static const char *NAMES[] = {"TSSE", "TENC", "TXXX", "COMM", "TSS", "TEN", "TXX", "COM"};
    for (int i = version == 2 ? 4 : 0; i < (version == 2 ? 8 : 4); i++)
      if (!memcmp(p, NAMES[i], version == 2 ? 3 : 4)) {
        int language = i % 4 == 3 && size > 4 ? 3 : 0; // COMM: three letters after the encoding
        add_text(t, p + head, p[head], language + 1, size);
      }
    p += head + size;
  }
}

size_t tags_start(const unsigned char *data, size_t size, Tags *tags) {
  size_t at = 0;
  while (size - at > 10 && !memcmp(data + at, "ID3", 3)) {
    const unsigned char *p = data + at;
    size_t length = syncsafe(p + 6), extended = 0;
    if (length > size - at - 10) length = size - at - 10;
    if (p[5] & 0x40 && length > 4 && p[3] > 2) extended = p[3] == 3 ? be(p + 10, 4) + 4 : syncsafe(p + 10);
    if (p[3] >= 2 && p[3] <= 4 && extended < length) read_frames(p + 10 + extended, p + 10 + length, p[3], tags);
    at += 10 + length + (p[5] & 0x10 ? 10 : 0); // 0x10: a footer follows
    if (at > size) return size;
  }
  return at;
}

size_t tags_end(const unsigned char *data, size_t size) {
  for (;;) {
    size_t cut = 0;
    if (size >= 128 && !memcmp(data + size - 128, "TAG", 3)) cut = 128; // ID3v1
    else if (size >= 32 && !memcmp(data + size - 32, "APETAGEX", 8)) {
      const unsigned char *p = data + size - 32;
      cut = (p[12] | p[13] << 8 | p[14] << 16 | (size_t)p[15] << 24) + (p[23] & 0x80 ? 32 : 0); // little endian; with header
    } else if (size >= 15 && !memcmp(data + size - 9, "LYRICS200", 9)) {
      cut = 15;
      size_t length = 0;
      for (int i = 0; i < 6; i++) length = length * 10 + (data[size - 15 + i] - '0') % 10;
      cut += length;
    }
    if (!cut || cut > size) return size;
    size -= cut;
  }
}

// ---- Xing/LAME header ----

static unsigned crc16(const unsigned char *p, size_t n) {
  static const unsigned short PART[16] = {0,      0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
                                          0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400};
  unsigned crc = 0;
  while (n--) { // four bits at a time
    crc ^= *p++;
    crc = crc >> 4 ^ PART[crc & 15];
    crc = crc >> 4 ^ PART[crc & 15];
  }
  return crc;
}

void header_read(const unsigned char *frame, int length, int side_info, size_t music, Header *h) {
  static const int METHOD[16] = {0,          METHOD_CBR, METHOD_ABR, METHOD_VBR, METHOD_VBR,
                                 METHOD_VBR, METHOD_VBR, 0,          METHOD_CBR, METHOD_ABR};
  const unsigned char *p = frame + 4 + side_info, *end = frame + length;
  memset(h, 0, sizeof *h);
  h->frames = h->bytes = -1;
  if (end - p < 8) return;
  if (!memcmp(p, "Info", 4)) h->info = 1;
  else if (memcmp(p, "Xing", 4)) return;
  int fields = be(p + 4, 4);
  int need = 8 + (fields & 1 ? 4 : 0) + (fields & 2 ? 4 : 0) + (fields & 4 ? 100 : 0) + (fields & 8 ? 4 : 0);
  if (end - p < need) return;
  h->present = 1;
  p += 8;
  if (fields & 1) h->frames = be(p, 4), p += 4;
  if (fields & 2) h->bytes = be(p, 4), p += 4;
  if (fields & 4) p += 100;
  if (fields & 8) p += 4;
  if (end - p < 36 || p[0] < 'A' || p[0] > 'z') return;
  for (int i = 0; i < 9 && p[i] >= 32 && p[i] < 127; i++) h->encoder[i] = p[i];
  for (int i = strlen(h->encoder); i > 0 && h->encoder[i - 1] == ' ';) h->encoder[--i] = 0;
  // Before 3.90, LAME wrote a longer version here, such as "LAME3.89 (beta)", and no settings.
  if (!strncmp(h->encoder, "LAME3.", 6) && atoi(h->encoder + 6) < 90) return;
  h->lame = 1;
  h->method = METHOD[p[9] & 15];
  h->lowpass = p[10] * 100;
  h->kbps = p[20];
  h->delay = p[21] << 4 | p[22] >> 4;
  h->padding = (p[22] & 15) << 8 | p[23];
  h->preset = (p[26] << 8 | p[27]) & 2047;
  h->music_bytes = be(p + 28, 4);
  h->checksums = (be(p + 28, 4) | be(p + 32, 4)) != 0; // the length and both checksums
  h->header_crc_ok = crc16(frame, p + 34 - frame) == be(p + 34, 2);
  size_t body = h->music_bytes - length;
  h->music_crc_ok = h->music_bytes >= length && body <= music && crc16(frame + length, body) == be(p + 32, 2);
}
