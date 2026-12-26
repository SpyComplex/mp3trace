// SPDX-License-Identifier: GPL-3.0-or-later
// Command line for the library: finds and reads the files, and prints text or JSON.
#define _GNU_SOURCE // nftw
#include <ftw.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mp3trace.h"

static const char USAGE[] = "usage: mp3trace [--deep] [--verbose] [--json] [-t THREADS] FILE|FOLDER ...\n";
static const char *KIND[] = {"note", "wrong label", "damaged", "re-encoded"};

typedef struct {
  char *path, *text; // text: the result, 0 until it is there
  int failed;
} Item;

static struct {
  Item *items;
  int count, capacity, next, printed, failed;
  int json, verbose, deep, many; // many: more than one file, so show the names
  pthread_mutex_t lock;
} job = {.lock = PTHREAD_MUTEX_INITIALIZER};

// ---- Output ----

static void json_string(FILE *out, const char *s) {
  fputc('"', out);
  for (; *s; s++) {
    unsigned char c = *s;
    if (c < 32) fprintf(out, "\\u%04x", c);
    else fprintf(out, c == '"' || c == '\\' ? "\\%c" : "%c", c);
  }
  fputc('"', out);
}

static void print_json(FILE *out, const Mp3File *f, const Findings *found) {
  static const char *METHOD[] = {"unknown", "CBR", "ABR", "VBR"}, *RESULT[] = {"ok", "wrong label", "damaged", "re-encoded"};
  const Header *h = &f->header;
  fprintf(out, "{\"result\":\"%s\",\"findings\":[", RESULT[found->worst]);
  for (int i = 0; i < found->count; i++) {
    fprintf(out, "%s{\"kind\":\"%s\",\"text\":", i ? "," : "", KIND[found->item[i].kind]);
    json_string(out, found->item[i].text);
    fputc('}', out);
  }
  fprintf(out,
          "],\"kbps\":%.1f,\"kbps_min\":%d,\"kbps_max\":%d,\"used_kbps\":%.1f,\"rate\":%d,\"channels\":%d,"
          "\"seconds\":%.2f,\"frames\":%ld,\"old_steps_pct\":%.2f,\"kbps_before\":%.0f,\"deep\":",
          f->kbps, f->kbps_min, f->kbps_max, f->used_kbps, f->rate, f->channels, f->seconds, f->frames, mp3_steps_pct(f),
          mp3_kbps_before(f));
  if (f->deep.state > 0) {
    fprintf(out, "{\"codec\":");
    if (f->deep.codec) json_string(out, f->deep.codec);
    else fprintf(out, "null");
    fprintf(out, ",\"rate\":%d,\"score\":%.1f,\"second_mp3_score\":%.1f}", f->deep.rate, f->deep.score, f->deep.moved);
  } else fprintf(out, "null");
  fprintf(out, ",\"header\":");
  if (!h->present) fprintf(out, "null");
  else {
    fprintf(out, "{\"type\":\"%s\",\"frames\":%ld,\"encoder\":", h->info ? "Info" : "Xing", h->frames);
    json_string(out, h->encoder);
    if (h->lame)
      fprintf(out,
              ",\"method\":\"%s\",\"preset\":%d,\"kbps\":%d,\"lowpass\":%d,\"checksums\":%s,\"header_crc_ok\":%s,\"music_"
              "crc_ok\":%s",
              METHOD[h->method], h->preset, h->kbps, h->lowpass, h->checksums ? "true" : "false",
              h->header_crc_ok ? "true" : "false", h->music_crc_ok ? "true" : "false");
    fputc('}', out);
  }
  fprintf(out, "}\n");
}

static void print_text(FILE *out, const Mp3File *f, const Findings *found) {
  static const char *RESULT[] = {"OK", "WRONG LABEL", "DAMAGED", "RE-ENCODED"};
  const Header *h = &f->header;
  char settings[64];
  int any = 0;
  mp3_settings(h, settings, sizeof settings);
  fprintf(out, "%s: ", RESULT[found->worst]);
  for (int i = 0; found->worst && i < found->count; i++) // --verbose also shows the notes
    if (found->item[i].kind != NOTE) fprintf(out, "%s%s", any++ ? "; " : "", found->item[i].text);
  if (!found->worst)
    fprintf(out, "%.0f kbit/s %s, %s", f->kbps, f->kbps_min == f->kbps_max && h->method < METHOD_ABR ? "CBR" : "VBR",
            *settings ? settings : "encoder not known");
  fputc('\n', out);
  if (!job.verbose) return;
  for (int i = 0; i < found->count; i++)
    if (found->item[i].kind == NOTE) fprintf(out, "  %s: %s\n", KIND[found->item[i].kind], found->item[i].text);
  fprintf(out, "  frames: %ld, %d to %d kbit/s, average %.1f kbit/s, %.1f kbit/s of it used\n", f->frames, f->kbps_min,
          f->kbps_max, f->kbps, f->used_kbps);
  fprintf(out, "  audio: MPEG-%s layer III, %d Hz, %s, %d:%02d\n",
          f->mpeg == 25  ? "2.5"
          : f->mpeg == 2 ? "2"
                         : "1",
          f->rate, f->channels == 1 ? "mono" : "stereo", (int)f->seconds / 60, (int)f->seconds % 60);
  if (f->steps.bands >= 500) fprintf(out, "  old rounding steps: in %.2f%% of the bands\n", mp3_steps_pct(f));
  else fprintf(out, "  old rounding steps: too little sound to tell\n");
  if (f->deep.state < 0) fprintf(out, "  deep search: not possible, it needs at least 10 s at 44.1 kHz or more\n");
  if (f->deep.state > 0)
    fprintf(out, "  deep search: other codec %s (score %.1f), second MP3 grid score %.1f\n",
            f->deep.codec ? f->deep.codec : "none", f->deep.score, f->deep.moved);
  if (!h->present) fprintf(out, "  header: none\n");
  else if (!h->lame) fprintf(out, "  header: %s, without encoder settings\n", h->info ? "Info" : "Xing");
  else {
    fprintf(out, "  header: %s", settings);
    if (h->lowpass) fprintf(out, ", lowpass %.1f kHz", h->lowpass / 1000.);
    if (!h->checksums) fprintf(out, ", no checksums\n");
    else
      fprintf(out, ", checksums: header %s, audio %s\n", h->header_crc_ok ? "correct" : "wrong",
              h->music_crc_ok ? "correct" : "wrong");
  }
  for (int i = 0; i < f->tags.count; i++) fprintf(out, "  tag: %s\n", f->tags.text[i]);
}

// ---- Files and folders ----

static int add_file(const char *path) {
  if (job.count == job.capacity) {
    Item *more = realloc(job.items, (job.capacity = job.capacity * 2 + 64) * sizeof *more);
    if (!more) return -1;
    job.items = more;
  }
  job.items[job.count] = (Item){strdup(path)};
  return job.items[job.count++].path ? 0 : -1;
}

// Links to files count, links to folders do not: they can lead out of the folder.
static int visit(const char *path, const struct stat *st, int type, struct FTW *at) {
  const char *name = path + at->base, *dot = strrchr(name, '.');
  if (type == FTW_DNR) fprintf(stderr, "error: cannot read the folder %s\n", path);
  if (type == FTW_DNR) job.failed = 1;
  if (!dot || name[0] == '.' || strcasecmp(dot, ".mp3")) return 0;
  struct stat target;
  if (type == FTW_SL && !stat(path, &target)) return S_ISREG(target.st_mode) ? add_file(path) : 0;
  return type == FTW_F && S_ISREG(st->st_mode) ? add_file(path) : 0;
}

static int by_path(const void *a, const void *b) { return strcmp(((const Item *)a)->path, ((const Item *)b)->path); }

static unsigned char *load(const char *path, size_t *size) {
  struct stat st;
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  unsigned char *data = fstat(fileno(f), &st) || !S_ISREG(st.st_mode) ? 0 : malloc(st.st_size + 1);
  if (data) *size = fread(data, 1, st.st_size, f);
  fclose(f);
  return data;
}

static void check_file(Item *item, int threads) {
  size_t size, length = 0;
  FILE *out = open_memstream(&item->text, &size);
  if (!out) {
    perror("mp3trace");
    exit(1);
  }
  unsigned char *data = load(item->path, &length);
  Mp3File f;
  Findings found;
  const char *error = data ? mp3_read(data, length, &f) : "cannot read the file";
  if (!error && job.deep && mp3_deep(data, threads, &f)) error = "out of memory";
  free(data);
  if (error) fprintf(out, job.json ? "{\"error\":\"%s\"}\n" : "error: %s\n", error);
  else {
    mp3_compare(&f, &found);
    if (job.json) print_json(out, &f, &found);
    else print_text(out, &f, &found);
  }
  item->failed = error != 0;
  fclose(out);
}

static void print_item(const Item *item) {
  if (job.json && job.many) { // the name becomes the first member of the object
    printf("{\"file\":");
    json_string(stdout, item->path);
    printf(",%s", item->text + 1);
  } else {
    FILE *out = item->failed && !job.json && !job.many ? stderr : stdout;
    if (job.many) fprintf(out, "%s: ", item->path);
    fputs(item->text, out);
  }
  fflush(stdout);
}

static void *work(void *arg) {
  int threads = *(int *)arg;
  pthread_mutex_lock(&job.lock);
  while (job.next < job.count) {
    Item *item = &job.items[job.next++], result = *item;
    pthread_mutex_unlock(&job.lock);
    check_file(&result, threads);
    pthread_mutex_lock(&job.lock);
    *item = result;
    for (; job.printed < job.count && job.items[job.printed].text; job.printed++) { // in the order of the names
      Item *ready = &job.items[job.printed];
      print_item(ready);
      job.failed |= ready->failed;
      free(ready->text);
      free(ready->path);
    }
  }
  pthread_mutex_unlock(&job.lock);
  return 0;
}

int main(int argc, char **argv) {
  int bad = 0, options = 1, threads = sysconf(_SC_NPROCESSORS_ONLN);
  for (int i = 1; i < argc; i++) {
    struct stat st;
    if (options && !strcmp(argv[i], "--")) options = 0;
    else if (options && !strcmp(argv[i], "-t") && i + 1 < argc) threads = atoi(argv[++i]);
    else if (options && !strcmp(argv[i], "--json")) job.json = 1;
    else if (options && !strcmp(argv[i], "--verbose")) job.verbose = 1;
    else if (options && !strcmp(argv[i], "--deep")) job.deep = 1;
    else if (options && argv[i][0] == '-') bad = 1;
    else if (!stat(argv[i], &st) && S_ISDIR(st.st_mode)) {
      int first = job.count;
      job.many = 1;
      char *folder = lstat(argv[i], &st) || !S_ISLNK(st.st_mode) ? strdup(argv[i]) : realpath(argv[i], 0);
      if (!folder || nftw(folder, visit, 32, FTW_PHYS)) {
        fprintf(stderr, "error: cannot read the folder %s\n", argv[i]);
        return 1;
      }
      free(folder);
      if (job.count > first) qsort(job.items + first, job.count - first, sizeof *job.items, by_path);
    } else if (add_file(argv[i])) return 1;
  }
  if (bad || (!job.count && !job.many)) {
    fputs(USAGE, stderr);
    return 2;
  }
  if (!job.count) {
    fputs("error: no MP3 files found\n", stderr);
    return 1;
  }
  job.many |= job.count > 1;
  if (threads < 1) threads = 1;
  int workers = job.count < threads ? job.count : threads, each = threads / workers, started = 0;
  pthread_t *th = malloc(workers * sizeof *th);
  while (th && started < workers - 1 && !pthread_create(&th[started], 0, work, &each)) started++;
  work(&each);
  for (int i = 0; i < started; i++) pthread_join(th[i], 0);
  free(th);
  free(job.items);
  return job.failed;
}
