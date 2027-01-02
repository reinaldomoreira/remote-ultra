#!/bin/bash
# try/run.sh <seconds> <rounds per start>
export PATH="$ANDROID_HOME/emulator:$PATH" ANDROID_AVD_HOME="$RUNNER_TEMP/avd" MSYS_NO_PATHCONV=1
id=$(jq -r .id packaging/brand.json).debug
mkdir -p results
end=$((SECONDS + $1)) boot=0
while [ $SECONDS -lt $end ]; do
  boot=$((boot + 1))
  adb emu kill > /dev/null 2>&1 || true
  timeout 30 sh -c 'while pgrep -f qemu-system > /dev/null; do sleep 0.5; done' || pkill -9 -f qemu-system
  emulator -avd phone -wipe-data -no-window -no-audio -no-boot-anim -no-snapshot -gpu swiftshader_indirect -memory 4096 > emulator.log 2>&1 &
  timeout 100 adb wait-for-device || continue
  adb root > /dev/null 2>&1
  timeout 200 adb wait-for-device shell 'until [ "$(getprop sys.boot_completed)" = 1 ]; do sleep 1; done' || { echo "boot $boot: no start"; continue; }
  adb install app/*.apk > /dev/null && adb install test-app/*.apk > /dev/null || { echo "boot $boot: no install"; continue; }
  adb push try/round.sh /data/local/tmp/round.sh > /dev/null 2>&1
  for round in $(seq 0 "$2"); do
    [ "$round" = 0 ] || adb shell pm clear "$id" > /dev/null
    kind=$([ "$round" = 0 ] && echo fresh || echo later)
    result=$(timeout 120 adb shell sh /data/local/tmp/round.sh "$id" | tail -n 1)
    echo "$kind ${result:-NOTHING} boot $boot round $round" | tee -a results/rounds.txt
    if [ "$result" != ok ]; then
      timeout 60 adb pull /data/local/tmp/out "results/$boot-$round-$result" > /dev/null
      cp emulator.log "results/$boot-$round-$result/"
    fi
  done
done
echo == total; cut -d' ' -f1,2 results/rounds.txt | sort | uniq -c
