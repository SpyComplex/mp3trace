// SPDX-License-Identifier: GPL-3.0-or-later
// mp3trace: finds out whether an MP3 file is what its metadata says. The functions do no input or output.
#ifndef MP3TRACE_H
#define MP3TRACE_H

#include <stddef.h>

// ---- What the file says about itself ----

enum { METHOD_UNKNOWN, METHOD_CBR, METHOD_ABR, METHOD_VBR };

typedef struct { // the Xing/Info header in the first frame, with LAME's extension
  int present;
  int info;           // the encoder wrote "Info" (CBR) and not "Xing" (VBR)
  long frames, bytes; // -1: not given
  int lame;           // the LAME extension is there; the values below come from it
  char encoder[10];
  int method;
  int preset;  // 8..320: bitrate, 410..500: V9..V0, others: old LAME presets, 0: not given
  int kbps;    // CBR: the bitrate, ABR: the target, VBR: the minimum; 255 means 255 or more
  int lowpass; // Hz, 0: not given
  int delay, padding;
  long music_bytes; // from the header frame to the last frame
  int checksums;    // 0: the encoder left them empty
  int header_crc_ok, music_crc_ok;
} Header;

typedef struct { // the ID3v2 texts that can contain encoder settings: TSSE, TENC, TXXX and COMM
  int count;
  char text[16][200]; // ASCII only
} Tags;

// ---- What the file is ----

typedef struct {                // rounding steps of an earlier encode, see steps.c
  long bands, hits;             // tested bands, and those where the old steps are visible
  double bits_now, bits_before; // size of the values in these bands, now and with the old steps
} Steps;

typedef struct {     // the result of the search in the decoded audio, see deep.c
  int state;         // 0: not done, 1: done, -1: not possible (sample rate below 44.1 kHz, or shorter than 10 s)
  const char *codec; // the earlier codec, 0: none found
  int rate;
  double score;
  double moved; // score of a second MP3 grid: 8 or more shows an earlier MP3 encode at a different position
} Deep;

typedef struct {
  size_t start, end;        // position of the frames in the file
  long frames;              // without the header frame
  int rate, channels, mpeg; // mpeg: 1, 2, or 25 for 2.5
  int kbps_min, kbps_max;
  double kbps, seconds;
  double used_kbps; // the part of the bitrate that contains audio data; the remainder is padding
  int gaps;         // places where the frames do not follow each other
  long junk;        // bytes in the gaps
  int truncated;    // the last frame is not complete
  int cut_start;    // the first frame needs data from a frame that is not there
  int lost;         // the same for later frames
  Steps steps;
  Deep deep;
  Header header;
  Tags tags;
} Mp3File;

// Returns 0, or an error message.
const char *mp3_read(const unsigned char *data, size_t size, Mp3File *out);

// Decodes the audio and searches it for an earlier codec. Same data as for mp3_read, which must be called first. Returns 0,
// or -1 if there is not enough memory.
int mp3_deep(const unsigned char *data, int threads, Mp3File *f);

// ---- Comparison ----

#define STEPS_THRESHOLD \
  3.0 // percent of the bands; one encode: usually below 0.5, an earlier encode with fewer bits: usually more than 5

enum { NOTE, WRONG_LABEL, DAMAGED, RE_ENCODED }; // a note does not change the result

typedef struct {
  int count, worst;
  struct {
    int kind;
    char text[160];
  } item[24];
} Findings;

void mp3_compare(const Mp3File *f, Findings *out);
double mp3_steps_pct(const Mp3File *f);
double mp3_kbps_before(const Mp3File *f);                    // estimate of the bitrate before the last encode, 0: not known
void mp3_settings(const Header *h, char *text, size_t size); // for example "LAME 3.100, V0"; "" if not known

// ---- Internal ----

typedef struct {
  _Alignas(8) unsigned char state[8192];
} StepReader; // starts with zeros
// Must get all frames, because a frame can use data from the frames before it. Only frames with `test` are examined.
void steps_frame(StepReader *r, const unsigned char *frame, int length, int test, Steps *out);

size_t tags_start(const unsigned char *data, size_t size, Tags *tags); // bytes of ID3v2 at the start
size_t tags_end(const unsigned char *data, size_t size);               // the size without the tags at the end
// frame: the complete first frame, `music` bytes follow it. Leaves h->present at 0 if this is a normal frame.
void header_read(const unsigned char *frame, int length, int side_info, size_t music, Header *h);

#endif
