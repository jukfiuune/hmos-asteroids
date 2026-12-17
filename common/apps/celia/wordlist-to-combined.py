#!/usr/bin/env python3
# A word-frequency list ("word count" per line, most frequent first, e.g. hermitdave/FrequencyWords) to LatinIME's
# combined format, which AOSP dicttool's makedict turns into the binary dictionary Celia Keyboard's engine (an AOSP
# LatinIME port) reads. Only words made of the given alphabet are kept; LatinIME's frequencies are 0..255 on a log
# scale, so counts map to 1..255 by their logarithm. The header date is fixed so the output is reproducible.
#   wordlist-to-combined.py <list.txt> <locale> <alphabet> <max words> > out.combined
import math
import sys

src, locale, alphabet, limit = sys.argv[1], sys.argv[2], set(sys.argv[3]), int(sys.argv[4])
words = []
for line in open(src, encoding="utf-8"):
    parts = line.split()
    if len(parts) != 2 or not parts[1].isdigit():
        continue
    w, c = parts[0].lower(), int(parts[1])
    if c < 2 or not set(w) <= alphabet:
        continue
    words.append((w, c))
seen, kept = set(), []
for w, c in words:
    if w not in seen:
        seen.add(w)
        kept.append((w, c))
kept = kept[:limit]
top = math.log(kept[0][1] + 1)
print("dictionary=main:%s,locale=%s,description=%s word list,date=%d,version=1"
      % (locale, locale, locale, 1700000000))
for w, c in kept:
    print(" word=%s,f=%d" % (w, max(1, min(255, round(math.log(c + 1) / top * 255)))))
