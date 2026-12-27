#!/usr/bin/env bash
# bench.sh <name> <level 0-12> [KEY=VALUE...]: on the phone, menus -> Free Skate in the n-th level right of the Foundry, then skates;
# prints fps per 5 s, the busiest threads with their cores, and errors. Plays with its own saves (test-saves/), never the player's.
# PGO=1, with a THPS3_PGO=gen build: the profile of the skating goes to build/run/android-<name>/thps3.profraw.
# qb.prx is changed for the test (every level open, one byte); the original is put back when the script ends.
cd "$(dirname "$0")/.."; N=$1; M=$2; shift 2; R=build/run/android-$N; L=$R/log.txt; mkdir -p $R
export PATH=${ANDROID_HOME:-$HOME/Android/sdk}/platform-tools:$PATH
A=local.thps3; F=/sdcard/Android/data/$A/files; P=$F/test-pad.txt
adb shell pidof $A >/dev/null && { echo "the game is already running on the phone"; exit 1; }
Q=$F/game_files/data/pre/qb.prx
trap 'adb shell am force-stop $A; adb push game_files/data/pre/qb.prx $Q >/dev/null 2>&1 || echo "qb.prx NOT put back: push it again"' EXIT
python3 -I - $R/qb.prx <<'PY' || exit
import sys
d=bytearray(open('game_files/data/pre/qb.prx','rb').read()); assert d[296892]==0,'another edition of the disc'; d[296892]=1
open(sys.argv[1],'wb').write(d)
PY
adb push $R/qb.prx $Q >/dev/null 2>&1 || exit 1; rm $R/qb.prx
adb shell "rm -rf $F/test-saves; mkdir $F/test-saves; : > $P; rm -f $F/game.log"
printf '%s\n' RECOMP_SAVE_DIR=$F/test-saves RECOMP_PAD_LIVE=$P RECOMP_PB_REPORT_MS=5000 "$@" > $R/env.txt; adb push $R/env.txt $F/test-env.txt >/dev/null 2>&1
adb shell am start -n $A/.GameActivity >/dev/null; : > $L
log() { adb exec-out cat $F/game.log > $L 2>/dev/null; adb shell pidof $A >/dev/null || { echo "the game ended"; tail -5 $L; exit 1; }; }
press() { for b; do case $b in [0-9]*) sleep $b;; *) adb shell "echo $b >> $P"; sleep .6;; esac; done; }
shot() { adb exec-out screencap -p > $R/$1.png; }
sleep "${BOOT:-6}"; press start 2.5 start 2.5 start "${MENU:-7}"; log; shot title
press down down a 3 a 3; for i in $(seq $M); do press right; done; shot menu; press 1 a "${LOAD:-12}"; log; shot start
B=$(grep -ac . $L); [ -z "${PGO:-}" ] || adb shell "rm -f $F/thps3.profraw; touch $F/pgo-reset"; press a:400 1 x 1 left:700 a:500 1 b; shot skate1; press right:900 a:300 1 y 1 up:800 a:600 2 x
adb shell 'p=$(pidof '$A'); for t in /proc/$p/task/*; do echo "$(sed "s/.*) //" $t/stat | cut -d" " -f12,13,37) $(cat $t/comm)"; done' 2>/dev/null \
  | awk '{print $1+$2, "cpu"$3, $4}' | sort -rn | head -6
press left:500 a:500 2 x right:600 a:500 2; log; shot skate2
[ -z "${PGO:-}" ] || { adb shell "touch $F/pgo-write"; sleep 5; adb pull $F/thps3.profraw $R/ 2>&1 | tail -1; adb shell rm $F/thps3.profraw; }
tail -n +$B $L | grep -aoE 'counters [0-9]+ s[^:]*: flips [0-9]+ \([0-9.]+/s\)|executor [0-9.]+ ms busy \+ [0-9.]+ ms waiting'
grep -aE 'FAULT|\[ICALL\] (Failed|target)|\[SCRIPT|\[UNIMPL|big cores:|VK_ERROR|DEVICE_LOST' $L | sort | uniq -c | cut -c1-200 | head
