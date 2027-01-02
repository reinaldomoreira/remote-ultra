#!/bin/bash
# try/run.sh <seconds> <plain|idle|control>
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
  kind=$2 what=(walk)
  case $kind in
    idle) s=$SECONDS; timeout 120 adb shell am wait-for-broadcast-idle > idle.txt 2>&1; echo "idle: $((SECONDS - s)) s, $? $(tail -n 1 idle.txt)" ;;
    control)
      if [ $((boot % 2)) = 0 ]; then
        kind=moonlight; adb install moonlight.apk > /dev/null; id=com.limelight
        what=(control com.limelight/.PcView '-n com.limelight/.preferences.StreamSettings')
      else
        kind=settings; id=com.android.settings
        what=(control com.android.settings/.Settings '-a android.settings.DISPLAY_SETTINGS')
      fi ;;
  esac
  result=$(timeout 120 adb shell "sh /data/local/tmp/round.sh $id ${what[0]} '${what[1]}' '${what[2]}'" | tail -n 1)
  echo "$kind ${result:-NOTHING} boot $boot" | tee -a results/rounds.txt
  timeout 60 adb pull /data/local/tmp/out "results/$boot-$kind-$result" > /dev/null
  cp emulator.log "results/$boot-$kind-$result/"
done
echo == total; cut -d' ' -f1,2 results/rounds.txt | sort | uniq -c
