#!/usr/bin/env bash
# Makes the films for gpu_tests/video.blood in out/films, out of ffmpeg's own test pictures and tones.
set -euo pipefail
cd "$(dirname "$0")/.."; mkdir -p out/films; cd out/films
make() { local out=$1; shift; [[ -f $out ]] || ffmpeg -hide_banner -loglevel error "$@" "$out"; }
picture() { echo "testsrc2=size=$1:rate=$2:duration=$3"; }
sound() { echo "aevalsrc=$1:sample_rate=$2:duration=$3"; }
stereo='sin(440*2*PI*t)|0.5*sin(660*2*PI*t+t*t)'
# As the game's own are: 1080p, H.264, stereo at 48 kHz.
make full.mp4 -f lavfi -i "$(picture 1920x1080 30 1.5)" -f lavfi -i "$(sound "$stereo" 48000 1.5)" -c:v libx264 -preset fast -pix_fmt yuv420p -c:a aac -shortest
# Neither side a multiple of 16, pixels that are not square, languages, 5.1, and a stream that cannot play at the end.
printf '1\n00:00:00,000 --> 00:00:01,000\nwords\n' > words.srt
make odd.mp4 -f lavfi -i "$(picture 500x282 25 2)" -f lavfi -i "$(sound '0.1*sin(440*t)|0.2*sin(550*t)|0.3*sin(660*t)|0.4*sin(77*t)|0.5*sin(880*t)|0.6*sin(990*t)' 44100 2)" \
    -f lavfi -i "$(sound 'sin(300*2*PI*t)' 44100 2)" -i words.srt -map 0 -map 1 -map 2 -map 3 -c:v libx264 -bf 3 -pix_fmt yuv420p -vf setsar=4/3 -c:a aac -c:s mov_text \
    -metadata:s:a:0 language=eng -metadata:s:a:1 language=jpn
# HEVC with 10 bits, and the sound first.
make deep.mp4 -f lavfi -i "$(sound 'sin(220*2*PI*t)' 48000 1.5)" -f lavfi -i "$(picture 640x360 30 1.5)" -map 0 -map 1 -c:v libx265 -x265-params log-level=error -pix_fmt yuv420p10le -tag:v hvc1 -c:a aac
# One that goes around: of an MP4 the original finds the beginning no more (FFmpeg takes its return to the file's
# first byte for a second film), and asks for it again and again.
make loop.ts -f lavfi -i "$(picture 320x240 30 1)" -f lavfi -i "$(sound "$stereo" 48000 1)" -c:v libx264 -g 5 -pix_fmt yuv420p -c:a aac
make silent.mp4 -f lavfi -i "$(picture 320x240 30 1)" -c:v libx264 -pix_fmt yuv420p
make sound.m4a -f lavfi -i "$(sound "$stereo" 32000 1)" -c:a aac
# One that breaks off, one that is none, and one without a stream that can play.
[[ -f cut.mp4 ]] || { ffmpeg -hide_banner -loglevel error -i odd.mp4 -map 0:0 -map 0:1 -c copy -movflags +faststart whole.mp4; head -c $(($(stat -c %s whole.mp4) / 2)) whole.mp4 > cut.mp4; rm whole.mp4; }
[[ -f none.mp4 ]] || head -c 20000 /dev/zero | tr '\0' 'x' > none.mp4
make words.mp4 -f lavfi -i "$(sound 'sin(300*t)' 44100 1)" -c:a libmp3lame
ls -l
