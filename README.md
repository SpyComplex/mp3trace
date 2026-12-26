# mp3trace

This tool examines MP3 files and answers two questions:

- Is the file what its metadata says?
- Was the audio in a lossy format before this MP3 was made?

For the first question, it compares two groups of data:

- **What the file says:** the header that the encoder wrote (Xing, Info or LAME), and the ID3v2 tags for encoder settings and
  comments.
- **What the file is:** all of its audio frames.

For the second question, it looks for the rounding steps of an earlier MP3 encoder. With `--deep`, it also decodes the audio
and looks for the blocks of an earlier MP3, AAC, HE-AAC, Vorbis or Opus encoder.

It is a small C library with a command-line tool. The names of files and folders have no effect on the result.

## Build

You must have a Unix system, a C compiler and the FFTW library (single precision). We did tests on Linux only.

The search of `--deep` comes from [codectrace](https://github.com/SpyComplex/Codectrace). Put its source code in a folder with
the name `codectrace`, beside the folder of this tool:

    git clone https://github.com/SpyComplex/Codectrace.git ../codectrace
    make

If it is in a different folder, use `make CODECTRACE=folder`. The compiler makes the program for your processor. To make a
program for other computers, use `make CFLAGS=-O3`.

To do a test, you must also have LAME and FFmpeg. Use a lossless track:

    make test FILE=track.flac

## Use

    ./mp3trace track.mp3
    ./mp3trace Music

If you give the tool a folder, it examines all MP3 files in the folder and in the folders in it. It does not follow links to
other folders.

    Music/01 First.mp3: OK: 256 kbit/s VBR, LAME 3.100, V0
    Music/02 Second.mp3: WRONG LABEL: the header says 320 kbit/s, the frames are 192 kbit/s
    Music/03 Third.mp3: RE-ENCODED: 320 kbit/s now, but it was an MP3 with about 126 kbit/s before

| Option | Function |
|---|---|
| `--deep` | Also decodes the audio and looks for an earlier codec. |
| `--verbose` | Also shows the data behind the result. |
| `--json` | Writes the result as JSON, one line for each file. |
| `-t THREADS` | Sets the number of threads. The default is the number of processor threads. |

The normal check is fast: usually the disk sets the speed. `--deep` needs approximately 7 seconds of processor time for each
track. On a processor with 6 cores and 12 threads (Ryzen 5 5600X), an album of 12 tracks takes 10 seconds and 1.7 GB of
memory. With fewer threads, the tool uses less memory.

If the tool cannot examine a file, it shows an error and continues. Then the exit status is 1.

## Results

| Result | Meaning |
|---|---|
| `OK` | The tool did not find a contradiction. This is not proof of a good source. |
| `RE-ENCODED` | The audio was in a lossy format before. |
| `WRONG LABEL` | The header or a tag does not agree with the frames, or the header was changed. |
| `DAMAGED` | Frames are missing, or have other data between them. |

`--verbose` can also show notes. A note does not change the result:

- **The start was cut off:** the first frame needs data that is not in the file. A program that cuts MP3 files without a new
  encode causes this.
- **The last frame is not complete:** up to 0.03 seconds are missing at the end. This is frequent in old files.
- **The audio data was changed:** the checksum that LAME wrote is not correct. A program that changes the volume can cause
  this, and also a defect.

## How the tool finds an earlier MP3 encode

1. An MP3 encoder divides the audio into blocks, and the spectrum of each block into bands.
2. It rounds the values of each band to multiples of a step. A low bitrate has large steps.
3. Most decoders remove the delay that the encoder added. Thus a second encoder uses the same blocks, and gets the rounded
   values of the first one.
4. The second encoder stores these values with smaller steps. The values are then near multiples of the old step, with
   gaps between them.
5. The tool looks for such gaps in up to 1000 frames. The result is `RE-ENCODED` if it finds them in 3% of the bands or more.

The old steps also give an estimate of the earlier bitrate.

| Test (3 tracks) | Bands with old steps |
|---|---|
| 128 kbit/s, 192 kbit/s, V2 or V0 to 320 kbit/s | 35 to 83% |
| 128 kbit/s, 192 kbit/s or V2 to V0 | 10 to 53% |
| The same to 320 kbit/s, with dither, changed volume, clipping or an equalizer between the encodes | 11 to 83% |
| V0 to V0 | 0.6 to 1.4% (not found) |
| One encode only | less than 0.2% |

In a library of 31 000 files, 99% of the files had less than 0.5%.

In these tests, the estimate was 113 to 129 kbit/s for 128 kbit/s sources, and 187 to 197 kbit/s for 192 kbit/s sources that
became 320 kbit/s. It is up to 20% too low for V0 and V2, and up to 27% too high if the audio was clipped between the encodes.

## How `--deep` operates

If the audio moved in time between two encodes, the second encoder uses different blocks. Then the old rounding steps are not
visible in the file. This occurs if the decoder did not remove the delay, or if a person cut the start.

`--deep` decodes the audio and does the transform of each codec again, at each possible block position. At the position of the
earlier encoder, many values are almost zero. The README of codectrace gives more data about this method.

| Test (3 tracks, to 320 kbit/s and V0) | Found with `--deep` |
|---|---|
| Same blocks, from 128 kbit/s, 192 kbit/s and V2 | 18 of 18 |
| Moved blocks, from 128 kbit/s, 192 kbit/s and V2 | 18 of 18 |
| V0 to 320 kbit/s, same blocks and moved blocks | 6 of 6 |
| V0 to V0, same blocks and moved blocks | 0 of 6 |
| From AAC (128 kbit/s) and Opus (140 kbit/s) | 12 of 12 |
| One encode only | 0 of 6 (correct) |

`--deep` gives no estimate of the earlier bitrate.

## Limits

- Without `--deep`, the tool finds only an earlier MP3 encode with the same blocks.
- Usually, the tool does not find an earlier encode that had the same quality or a better quality.
- The tool does not find an earlier encode if the speed or the pitch changed.
- `--deep` needs at least 10 seconds of audio at 44.1 kHz or more. It does not find an MP3 encode that moved less than 17
  samples.
- The result does not show the cause. Some artists use lossy files in their music, or publish it in this quality.
- Music that contains only pure tones can cause an incorrect `RE-ENCODED` result.
- Many encoders write no header. Then only the tags can contain an incorrect label.
- The tool does not read free-format MP3 files.

## Files

| File | Function |
|---|---|
| `mp3trace.h` | The library interface. The functions do not read or write files. |
| `frames.c` | Reads all frames. |
| `tags.c` | Reads the tags and the header. |
| `steps.c` | Finds the rounding steps of an earlier encode. |
| `deep.c` | Decodes the audio and starts the search of codectrace. |
| `minimp3.h` | Reads the MP3 data: [minimp3](https://github.com/lieff/minimp3), not changed. |
| `claims.c` | Compares the header and the tags with the frames. |
| `main.c` | The command-line tool. |
| `test.sh` | The test. |

## License

GPL-3.0-or-later. See `LICENSE`. `minimp3.h` is in the public domain (CC0). The program uses
codectrace (GPL-3.0-or-later) and [FFTW](https://www.fftw.org) (GPL, version 2 or later).
