#!/bin/bash
# try/run.sh <seconds> <fresh|load>   fresh: the new app after each boot. load: old, new and stock in turns on one busy phone
export PATH="$ANDROID_HOME/emulator:$PATH" ANDROID_AVD_HOME="$RUNNER_TEMP/avd"
id=$(jq -r .id packaging/brand.json).debug
mkdir -p results
end=$((SECONDS + $1)) n=0
start() {
  adb emu kill > /dev/null 2>&1 || true
  timeout 30 sh -c 'while pgrep -f qemu-system > /dev/null; do sleep 0.5; done' || pkill -9 -f qemu-system
  emulator -avd phone -wipe-data -no-window -no-audio -no-boot-anim -no-snapshot -gpu swiftshader_indirect -memory 4096 > emulator.log 2>&1 &
  timeout 100 adb wait-for-device || return 1
  adb root > /dev/null 2>&1
  timeout 200 adb wait-for-device shell 'until [ "$(getprop sys.boot_completed)" = 1 ]; do sleep 1; done'
}
[ "$2" = fresh ] || { start && sleep 60 && adb install apks/moonlight.apk; }
while [ $SECONDS -lt $end ]; do
  n=$((n + 1)) kind=new
  if [ "$2" = fresh ]; then kind=$([ $((n % 2)) = 0 ] && echo new || echo old); start || { echo "boot $n: no start"; continue; }
  else kind=$(echo old new stock | cut -d' ' -f$((n % 3 + 1))); fi
  adb push try/round.sh /data/local/tmp/round.sh > /dev/null 2>&1
  if [ $kind = stock ]; then
    adb shell pm clear com.limelight > /dev/null
    what="com.limelight control com.limelight/.PcView '-n com.limelight/.preferences.StreamSettings'"
  else
    adb uninstall $id.test > /dev/null 2>&1; adb uninstall $id > /dev/null 2>&1
    adb install apks/$kind.apk > /dev/null && adb install apks/test-old.apk > /dev/null || { echo "no install"; continue; }
    what="$id walk '' ''"
  fi
  result=$(timeout 120 adb shell "sh /data/local/tmp/round.sh $what $2" | tail -n 1)
  echo "$2 $kind ${result:-NOTHING} $n" | tee -a results/rounds.txt
  if [ "$result" != ok ] || [ $n -le 6 ]; then
    timeout 60 adb pull /data/local/tmp/out "results/$n-$kind-$result" > /dev/null
  fi
done
