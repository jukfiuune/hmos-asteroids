#!/bin/bash
# Celia Keyboard's prediction dictionaries for the languages we add (seed-celia.sh puts them where its engine, an
# AOSP LatinIME port, opens them: el1 files/dict/<lang>/<lang>_0/<lang>_0). Huawei downloads these from its cloud
# behind device attestation; ours are AOSP LatinIME binary dictionaries (format 202, which the engine reads):
#   ru: AOSP LatinIME's own main_ru.dict (Apache-2.0), fetched as is.
#   bg: AOSP has none. Built with AOSP's dicttool (compiled here from LatinIME's sources with javac; the "test"
#       command is left out, it needs junit) from hermitdave/FrequencyWords' Bulgarian 50k list (OpenSubtitles 2018
#       word counts; content CC-BY-SA-4.0, code MIT): Bulgarian-alphabet words only, counts on LatinIME's log scale
#       (wordlist-to-combined.py). The output is deterministic and checked against BG_SHA.
# Sources are pinned by commit; the fetched tarballs aren't byte-stable, so the outputs are what is checked.
# Output: $HARMONY_BUILD/apps/celia/dict/{ru_0,bg_0}; tools in $HARMONY_BUILD/tools/latinime-<commit>/.
#   build-dicts.sh
set -e
HB=${HARMONY_BUILD:-$HOME/harmony-build}
HERE=$(cd "$(dirname "$0")" && pwd)
LATINIME=127336e9f29d69607eab55982324b210279ae8c5
GS=https://android.googlesource.com/platform/packages/inputmethods/LatinIME
RU_SHA=a26e9f1af3df20d253d866d3816293e2baad26e3cfc9c0e52b33bfb839a83862
FW=525f9b560de45753a5ea01069454e72e9aa541c6
FW_URL=https://raw.githubusercontent.com/hermitdave/FrequencyWords/$FW/content/2018/bg/bg_50k.txt
FW_SHA=b0faf13173216e0006ba548d57a621ae1df0fb3e888738df1b9ec09d210903c9
BG_SHA=7110594e49aac51337b8308a4c367f47e0215cca7367eca0333a17b80b0a9157
T=$HB/tools/latinime-$LATINIME
OUT=$HB/apps/celia/dict
mkdir -p $T $OUT

check() { echo "$2  $1" | sha256sum -c --quiet || { echo "sha256 mismatch: $1" >&2; exit 1; }; }

# dicttool: LatinIME's dicttool, makedict and their dependencies (java/Android.bp's dicttool_deps).
if [ ! -f $T/classes/com/android/inputmethod/latin/dicttool/Dicttool.class ]; then
    S=$T/src
    for d in tools/dicttool common java/src/com/android/inputmethod/latin/makedict \
             java/src/com/android/inputmethod/latin/define tests/src/com/android/inputmethod/latin/makedict; do
        mkdir -p $S/$d
        curl -sfL "$GS/+archive/$LATINIME/$d.tar.gz" | tar -xz -C $S/$d
    done
    L=java/src/com/android/inputmethod/latin
    for f in $L/BinaryDictionary $L/DicTraverseSession $L/Dictionary $L/NgramContext $L/SuggestedWords \
             $L/settings/SettingsValuesForSuggestion $L/utils/BinaryDictionaryUtils $L/utils/CombinedFormatUtils \
             $L/utils/JniUtils tests/src/com/android/inputmethod/latin/utils/ByteArrayDictBuffer; do
        mkdir -p $S/$(dirname $f)
        curl -sfL "$GS/+/$LATINIME/$f.java?format=TEXT" | base64 -d > $S/$f.java
    done
    sed -i 's|^\(\s*\)Dicttool.addCommand("test", Test.class);|\1// test command left out (needs junit)|' \
        $S/tools/dicttool/src/com/android/inputmethod/latin/dicttool/CommandList.java
    # Stand-ins for the two annotations (jsr305) and junit's TestCase the sources name.
    mkdir -p $S/stub/javax/annotation $S/stub/junit/framework
    for a in Nonnull Nullable; do
        printf 'package javax.annotation;\npublic @interface %s {}\n' $a > $S/stub/javax/annotation/$a.java
    done
    printf 'package junit.framework;\npublic class TestCase {}\n' > $S/stub/junit/framework/TestCase.java
    (cd $S && find tools/dicttool/src tools/dicttool/compat common/src $L/makedict $L/define \
        tests/src/com/android/inputmethod/latin/makedict stub -name '*.java' \
        | grep -v -E 'Tests?\.java$|compat/android/test/|^java/src/com/android/inputmethod/latin/define/JniLibName\.java$'
     for f in BinaryDictionary DicTraverseSession Dictionary NgramContext SuggestedWords \
              settings/SettingsValuesForSuggestion utils/BinaryDictionaryUtils utils/CombinedFormatUtils utils/JniUtils; do
         echo $L/$f.java; done; echo tests/src/com/android/inputmethod/latin/utils/ByteArrayDictBuffer.java) > $T/srcs
    # compat/ has its own JniLibName; the one in java/ is left out above.
    (cd $S && javac -nowarn -encoding UTF-8 -d $T/classes @$T/srcs)
fi

mkdir -p $OUT/ru_0 $OUT/bg_0
curl -sfL "$GS/+/$LATINIME/java/res/raw/main_ru.dict?format=TEXT" | base64 -d > $OUT/ru_0/ru_0
check $OUT/ru_0/ru_0 $RU_SHA

W=$HB/tools/bg-wordlist-$FW
mkdir -p $W
[ -f $W/bg_50k.txt ] || curl -sfL "$FW_URL" -o $W/bg_50k.txt
check $W/bg_50k.txt $FW_SHA
python3 -I $HERE/wordlist-to-combined.py $W/bg_50k.txt bg "абвгдежзийклмнопрстуфхцчшщъьюяѝ" 50000 > $W/bg.combined
java -cp $T/classes com.android.inputmethod.latin.dicttool.Dicttool makedict -s $W/bg.combined -d $OUT/bg_0/bg_0 -2 \
    >/dev/null
check $OUT/bg_0/bg_0 $BG_SHA
ls -l $OUT/*/*
