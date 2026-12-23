# TEMPORARY: starts the host without a display many times, as test-deb.sh does. loop.sh <folder with the .deb> <times>
export DEBIAN_FRONTEND=noninteractive
apt-get update -q > /dev/null; apt-get install -yq gdb curl procps "$1"/*.deb > /tmp/apt.log 2>&1 || { tail /tmp/apt.log; exit 1; }
dpkg -l | grep -E 'sunshine|remote-ultra'
useradd -m tester; ulimit -c unlimited; exe=$(readlink -f /usr/bin/sunshine)
runuser -u tester -- env HOME=/home/tester sunshine --creds e2e e2e > /dev/null 2>&1
died=0 up=0
for i in $(seq "$2"); do
  HOME=/home/tester setpriv --reuid tester --regid tester --clear-groups --inh-caps=-all sunshine > /tmp/l 2>&1 & p=$!
  ok=
  for _ in $(seq 150); do kill -0 $p 2>/dev/null || break; curl -sfku e2e:e2e -o /dev/null https://127.0.0.1:47990/api/clients/list && { ok=1; break; }; sleep 0.2; done
  [ -z "$ok" ] || up=$((up + 1))
  sleep 0.3
  if kill -0 $p 2>/dev/null; then kill $p; wait $p; c=$?; [ $c = 0 ] || echo "$i ended with $c"; else wait $p; c=$?; died=$((died + 1)); echo "$i DIED, code $c"; [ $died -gt 3 ] || tail -n 15 /tmp/l; fi
done 2>&1
echo "== $1 x$2: $up answered, $died died"
for c in $(ls /tmp/core.* 2>/dev/null | head -4); do echo "==== $c"; gdb -batch -ex 'bt 40' -ex 'thread apply all bt 12' "$exe" "$c" 2>/dev/null | grep -v '^\[New LWP' | cut -c1-220 | head -200; done; true
