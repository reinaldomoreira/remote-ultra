# On the phone, as root. Starts the walk, and ends at its next step after the settings, or when the app froze
app=$1 mode=$2 out=/data/local/tmp/out
rm -rf $out; mkdir -p $out; rm -f /data/anr/*
logcat -c
hogs=
if [ "$5" = load ]; then for n in 1 2 3 4; do nice -n -10 sh -c 'while :; do :; done' & hogs="$hogs $!"; done; fi
case $mode in
  walk) am instrument -w -e language en $app.test/com.limelight.remote_ultra.AccountWalk > $out/walk.txt 2>&1 & ;;
  *) { am start -W -n $3; sleep 0.5; am start -W $4; sleep 0.3; input keyevent BACK; sleep 3; log -t ActivityManager InviteActivity; } > $out/walk.txt 2>&1 & ;;
esac
logcat -b system,main -m 1 -e 'pause timeout for|InviteActivity|InviteAct|INSTRUMENTATION|finished inst' ActivityTaskManager:V ActivityManager:V '*:S' > $out/hit.txt &
watch=$!
i=0
while kill -0 $watch 2> /dev/null && [ $i -lt 60 ]; do sleep 0.5; i=$((i + 1)); done
kill $watch 2> /dev/null
pid=$(pidof $app)
[ -z "$hogs" ] || kill $hogs
if grep -q 'pause timeout' $out/hit.txt || [ $i -ge 60 ]; then
  for n in 1 2 3; do date +%s.%N; dumpsys SurfaceFlinger; sleep 0.3; done > $out/sf.txt 2>&1
  dumpsys window windows > $out/window.txt 2>&1
  {
    date; cat /proc/loadavg
    echo "== main"; for f in stat wchan stack status; do cat /proc/$pid/task/$pid/$f; echo; done
    kill -3 $pid
    echo "== top"; top -H -b -n 1 -m 40 -o PID,TID,S,%CPU,TIME+,CMD
    echo "== native"; debuggerd -b $pid
    echo "== binder"; cat /sys/kernel/debug/binder/transactions /dev/binderfs/binder_logs/transactions 2> /dev/null | head -n 300
    echo "== main again"; cat /proc/$pid/task/$pid/stat
    kill -3 $pid
    echo "== surfaceflinger"; debuggerd -b $(pidof surfaceflinger)
    echo "== system_server"; kill -3 $(pidof system_server)
    sleep 1
    echo "== native again"; debuggerd -b $pid
    date
  } > $out/dump.txt 2>&1
  sleep 6
  for f in /data/anr/*; do echo "=== $f"; cat $f; done > $out/anr.txt 2>&1
  logcat -d -v threadtime > $out/logcat.txt
  if grep -q 'dispatching timed out' $out/logcat.txt $out/walk.txt; then echo FROZEN; else echo SLOW; fi
else
  logcat -d -v threadtime > $out/logcat.txt
  echo ok
fi
am force-stop $app; am force-stop $app.test
