# TEMPORARY: under Xvfb with a real tray: environment changes, tray tests, then signals to a host with an icon
stalonetray & sleep 1
export HOME=$(mktemp -d); cd "$HOME"
cp "$1/ours/unstripped" ./nocap; gcc -shared -fPIC -o envlog.so "$1/tooling/exit-loop/envlog.c" -ldl
LD_PRELOAD=$PWD/envlog.so ./nocap > env.log 2>&1 & p=$!; sleep 12; kill $p; wait $p; echo "== environment run ended with $?"; grep '^ENV' env.log | sort | uniq -c; grep -i 'tray' env.log
(cd "$1/sunshine/build/tests" && ./test_sunshine --gtest_filter='SystemTrayTest.*' 2>&1 | grep -E '^\[|Failure|Skipped|unavailable' | tail -50)
for what in TERM INT early; do
  declare -A codes=(); icons=0; slowest=0
  for i in $(seq 60); do
    sunshine > host.log 2>&1 & p=$!
    if [ $what = early ]; then for _ in $(seq 200); do grep -q 'Starting system tray' host.log && break; sleep .02; done; sleep .0$((i % 10)); s=TERM
    else for _ in $(seq 100); do curl -sk -o /dev/null https://127.0.0.1:47990/ && break; sleep .2; done; sleep .3; s=$what; fi
    b=$(date +%s%N); kill -$s $p; wait $p; c=$?; t=$((($(date +%s%N) - b) / 1000000))
    codes[$c]=$((${codes[$c]:-0} + 1)); grep -q 'System tray created' host.log && icons=$((icons + 1)); [ $t -le $slowest ] || slowest=$t
    [ $c = 0 ] || [ ${codes[$c]} -gt 1 ] || tail -n 12 host.log
  done
  for c in "${!codes[@]}"; do echo "== $what x60 with a tray: exit code $c ${codes[$c]} times; icon shown in $icons; slowest end $slowest ms"; done
done 2>&1 | grep -v 'line [0-9]*: '
