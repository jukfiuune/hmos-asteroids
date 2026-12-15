#!/bin/bash
# Makes the boot animation's frames from the donor's boot video (sys_prod/etc/bootanimation/cust_bootvideo.mp4,
# 1260x2844 at 60 fps): 240 frames at 30 fps, scaled to the panel's width and cropped to its height (1080x2392), as
# PNGs, with config.json beside them; then make-bootpic.py packs them into bootpic.zip.
#
#   make-frames.sh <out.zip>
# Needs the host's ffmpeg: its scaler's rounding has changed between releases, so frames can differ by a few levels
# from one ffmpeg to the next (the old build tree's were made with ffmpeg 9.0.2).
set -e
. "$(dirname "$0")/../../../build/env.sh"
H=$(cd "$(dirname "$0")" && pwd)
OUT=$(realpath "$1")
T=$OUT.frames
rm -rf $T && mkdir -p $T
# Single-threaded and -bitexact, so the frames depend only on the ffmpeg version (recorded in BUILD-REPRO.md).
ffmpeg -v error -threads 1 -i $HB/donor/pura70proplus-7.0.0.107/x/sys_prod/etc/bootanimation/cust_bootvideo.mp4 \
    -vf "fps=30,scale=1080:-2,crop=1080:2392" -filter_threads 1 -threads 1 -bitexact $T/bootpic_%03d.png
[ "$(ls $T | wc -l)" = 240 ] || { echo "expected 240 frames, got $(ls $T | wc -l)" >&2; exit 1; }
cp $H/config.json $T/
python3 $H/make-bootpic.py $T $OUT.new >/dev/null
rm -rf $T && mv $OUT.new $OUT
