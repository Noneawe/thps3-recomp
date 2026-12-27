#!/usr/bin/env bash
# run-test.sh <name> <seconds> [KEY=VALUE...]: runs the game with frame dumps every 5 s; build/run/<name>/ gets log.txt and sheet.png.
# Tests play on a copy of saves/ (build/test/saves, made once; delete it for a fresh one), never on the real profile.
# GAME=<folder> plays on another copy of the disc.
# A line "btn[:ms]" appended to build/run/<name>/pad.txt presses that button.
cd "$(dirname "$0")"; N=$1; S=$2; shift 2; R=$PWD/build/run/$N; T=build/test
mkdir -p $T/build; [ -d $T/saves ] || { [ -d saves ] && cp -a saves $T/saves || mkdir $T/saves; }
ln -sfn "$PWD/build/bin" $T/build/bin; ln -sfn "${GAME:-$PWD/game_files}" $T/game_files
rm -rf "$R"; mkdir -p "$R"; : > "$R/pad.txt"
cd $T; env RECOMP_FB_DUMP="$R/f" RECOMP_PB_REPORT_MS=5000 RECOMP_PAD_LIVE="$R/pad.txt" "$@" timeout -s TERM -k 3 "$S" build/bin/thps3 > "$R/log.txt" 2>&1
echo "exit $?"; cd - > /dev/null
python3 - "$R" <<'PY'
import glob,sys
from PIL import Image
r=sys.argv[1]; fs=sorted(glob.glob(r+'/f*.bmp')); w,h=426,320
o=Image.new('RGB',(w*3,h*max(1,(len(fs)+2)//3)))
for i,f in enumerate(fs): o.paste(Image.open(f).convert('RGB').resize((w,h)),(i%3*w,i//3*h))
o.save(r+'/sheet.png'); print(len(fs),'frames')
PY
grep -aE 'FAULT|\[ICALL\] (Failed|target)|\[STUB|not detected' "$R/log.txt" | sort | uniq -c | head -20
grep -a '\[FILE\]' "$R/log.txt" | tail -n 4 | cut -c1-140
