# TEMPORARY: inside a bare Ubuntu container: install one package, start it as an ordinary user, print the stacks.
export DEBIAN_FRONTEND=noninteractive
{ apt-get update; apt-get install -y "$1"/*.deb gdb python3 libcap2-bin; } > /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; exit 1; }
useradd -m player
exe=$(readlink -f /usr/bin/sunshine); caps=$(getcap "$exe" | cut -d' ' -f2); echo "$exe has $caps"
if [ -f "$1/unstripped" ]; then install -m 755 "$1/unstripped" /opt/sunshine; exe=/opt/sunshine; [ -z "$caps" ] || setcap "$caps" $exe; fi
for workers in 1 4; do setpriv --reuid player --regid player --clear-groups --inh-caps=-all bash -c "cd /tmp; ulimit -c unlimited; PYTHONUNBUFFERED=1 python3 /w/tooling/exit-loop/starts.py $exe $(($2 / 2)) $workers"; done
ls -la /tmp/core.* 2>/dev/null | head
for c in $(ls /tmp/core.* 2>/dev/null | head -6); do echo "==== $c"; gdb -batch -ex 'bt 40' -ex 'echo OTHERS\n' -ex 'thread apply all bt 14' "$exe" "$c" 2>/dev/null | grep -vE '^\[New LWP|^warning' | cut -c1-260 | head -170; done
true
