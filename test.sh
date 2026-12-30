#!/bin/bash
# Encodes 30 s of a lossless track with LAME, forges and damages the files, and checks each result.
# Usage: test.sh track.flac
set -u
[ -f "${1:-}" ] || { echo "usage: $0 lossless-track.flac"; exit 2; }
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
here=$(cd "$(dirname "$0")" && pwd); failed=0; option=

check() { # expected result, expected text, file
  local got; got=$("$here/mp3trace" $option --verbose "$dir/$3" 2>&1)
  if [[ $got == "$1"* && $got == *"$2"* ]]; then echo "ok    $3"; else echo "FAIL  $3: expected $1 .. $2, got $got"; failed=1; fi
}
size() { stat -c %s "$dir/$1"; }

ffmpeg -v error -i "$1" -map 0:a -map_metadata -1 -ac 2 -ar 44100 -c:a pcm_s16le -t 30 "$dir/a.wav" || exit 2
cd "$dir" || exit 2
lame --quiet -V0 a.wav v0.mp3 & lame --quiet -V2 a.wav v2.mp3 & lame --quiet -b 320 a.wav 320.mp3 &
lame --quiet -b 192 a.wav 192.mp3 & lame --quiet --abr 200 a.wav abr.mp3 & lame --quiet -b 320 -p a.wav crc.mp3 &
lame --quiet -b 192 -t a.wav no-header.mp3 & lame --quiet -b 64 --resample 22.05 -m m a.wav mpeg2-mono.mp3 &
lame --quiet -V0 --add-id3v2 --tt Title a.wav id3.mp3 & lame --quiet -V0 --tc "LAME -V 0" a.wav true-comment.mp3 &
lame --quiet -b 192 --add-id3v2 --tc "320 kbps" a.wav comment.mp3 &
ffmpeg -v error -i a.wav -c:a libmp3lame -q:a 0 ffmpeg.mp3 &
ffmpeg -v error -f lavfi -i anullsrc=r=44100:cl=stereo -t 10 -c:a pcm_s16le silence.wav && lame --quiet -V0 silence.wav silence.mp3 &
wait

again() { # source, options, result: decodes and encodes again
  lame --quiet --decode "$1" "$3.wav" && lame --quiet $2 "$3.wav" "$3" && rm "$3.wav"
}
lame --quiet -b 128 a.wav 128.mp3
again 128.mp3 "-b 320" 128-to-320.mp3 & again 192.mp3 "-b 320" 192-to-320.mp3 & again v2.mp3 "-b 320" v2-to-320.mp3 &
again 128.mp3 -V0 128-to-v0.mp3 &
other() { # encoder options, extension, FFmpeg options for the decoder, result: another codec, or moved audio
  ffmpeg -v error -i a.wav $1 "$4.$2" && ffmpeg -v error $3 -i "$4.$2" -ar 44100 "$4.wav" && lame --quiet -b 320 "$4.wav" "$4" && rm "$4.wav"
}
other "-c:a aac -b:a 128k" m4a "" aac.mp3 & other "-c:a libopus -b:a 140k" opus "" opus.mp3 &
other "-c:a libvorbis -q:a 4" ogg "" vorbis.mp3 & other "-c:a libmp3lame -b:a 128k" mp3 "-ss 0.0101" moved.mp3 &
other "-ar 48000 -c:a aac -b:a 128k" m4a "" aac48.mp3 &
 again v0.mp3 "-b 320" v0-to-320.mp3 &
wait

# 417 bytes: a frame of 128 kbit/s holds LAME's header in VBR files, 626 bytes: 192 kbit/s
{ head -c 417 v0.mp3; tail -c +$((626 + 1)) 192.mp3; } > v0-header-on-192.mp3
cp 192.mp3 edited-preset.mp3; printf '\x01\x40' | dd of=edited-preset.mp3 bs=1 seek=182 conv=notrunc status=none
head -c $(($(size v0.mp3) / 2)) v0.mp3 > cut-end.mp3
tail -c 300000 no-header.mp3 > cut-start.mp3
{ head -c 200000 v0.mp3; head -c 5000 /dev/zero; tail -c +200001 v0.mp3; } > zeros-inside.mp3
{ head -c 200000 192.mp3; tail -c +300001 192.mp3; } > bytes-missing.mp3
cp 192.mp3 changed-byte.mp3; printf 'XYZ' | dd of=changed-byte.mp3 bs=1 seek=250300 conv=notrunc status=none
cp 320.mp3 no-checksums.mp3; head -c 8 /dev/zero | dd of=no-checksums.mp3 bs=1 seek=184 conv=notrunc status=none
cp v0.mp3 old-lame.mp3; printf 'LAME3.89 (beta)' | dd of=old-lame.mp3 bs=1 seek=156 conv=notrunc status=none
head -c -100 no-header.mp3 > last-frame.mp3
head -c 100000 a.wav > not-mp3.mp3

check OK "V0" v0.mp3
check OK "V2" v2.mp3
check OK "320 kbit/s CBR" 320.mp3
check OK "192 kbit/s CBR" 192.mp3
check OK "ABR 200" abr.mp3
check OK "320 kbit/s CBR" crc.mp3
check OK "encoder not known" no-header.mp3
check OK "MPEG-2 layer III, 22050 Hz, mono" mpeg2-mono.mp3
check OK "V0" id3.mp3
check OK "tag: LAME -V 0" true-comment.mp3
check OK "Lavc" ffmpeg.mp3
check OK "VBR, LAME" silence.mp3
for f in 128-to-320 192-to-320 v2-to-320 128-to-v0 v0-to-320; do check RE-ENCODED "it was an MP3" $f.mp3; done
check "WRONG LABEL" "the header says VBR, the frames are 192 kbit/s CBR" v0-header-on-192.mp3
check "WRONG LABEL" "the header says 320 kbit/s, the frames are 192 kbit/s" edited-preset.mp3
check "WRONG LABEL" "its checksum is wrong" edited-preset.mp3
check "WRONG LABEL" "a tag says 320 kbit/s, the frames are 192 kbit/s" comment.mp3
check DAMAGED "frames are missing" cut-end.mp3
check DAMAGED "not MP3 frames" zeros-inside.mp3
check DAMAGED "frames are missing" bytes-missing.mp3
check OK "the start was cut off" cut-start.mp3
check OK "the audio data was changed" changed-byte.mp3
check OK "no checksums" no-checksums.mp3
check OK "VBR, LAME 3.89" old-lame.mp3
check OK "the last frame is not complete" last-frame.mp3
check "error" "not an MP3 file" not-mp3.mp3
option=--deep
check OK "other codec none" 320.mp3
check OK "other codec none" v0.mp3
check RE-ENCODED "it was an MP3 before" moved.mp3
check RE-ENCODED "in AAC format" aac.mp3
check RE-ENCODED "in AAC format before (48000 Hz)" aac48.mp3
check RE-ENCODED "in Opus format" opus.mp3
check RE-ENCODED "in Vorbis format" vorbis.mp3
check OK "not possible" mpeg2-mono.mp3
exit $failed
