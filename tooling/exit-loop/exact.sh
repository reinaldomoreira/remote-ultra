# TEMPORARY: the package test's own loop, more starts, with stacks from the core files.
export DEBIAN_FRONTEND=noninteractive
apt-get update -q > /dev/null; apt-get install -yq gdb curl procps libcap2-bin "$1"/*.deb > /dev/null 2>&1
useradd -m t; ulimit -c unlimited; exe=$(readlink -f /usr/bin/sunshine); [ ! -f "$1/unstripped" ] || { caps=$(getcap "$exe" | cut -d' ' -f2); install -m 755 "$1/unstripped" "$exe"; [ -z "$caps" ] || setcap "$caps" "$exe"; }
died=0
for i in $(seq "$2"); do
  HOME=/home/t setpriv --reuid t --regid t --clear-groups --inh-caps=-all sunshine > /tmp/l 2>&1 & p=$!
  for _ in $(seq 60); do sleep 0.2; kill -0 $p 2>/dev/null || break; curl -sk -o /dev/null https://127.0.0.1:47990/ && break; done
  sleep 0.5
  if kill -0 $p 2>/dev/null; then kill $p; wait $p; c=$?; [ $c = 0 ] || echo "$i ended with $c"; else wait $p; died=$((died + 1)); echo "$i DIED, code $?"; [ $died -gt 4 ] || tail -n 25 /tmp/l; fi
done 2>&1
echo "== $1 x$2: $died died"; ls -la /tmp/core.* 2>/dev/null | head -20
for c in $(ls /tmp/core.* 2>/dev/null | head -5); do echo "==== $c"; gdb -batch -ex 'bt 50' -ex 'info registers' -ex 'x/6i $pc' -ex 'echo OTHERS\n' -ex 'thread apply all bt 25' "$exe" "$c" 2>/dev/null | grep -v '^\[New LWP' | cut -c1-260 | head -400; done; true
