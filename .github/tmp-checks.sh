#!/usr/bin/env bash
# TEMPORARY: each test fails without its code, and what the new buttons look like
set -u
cd moonlight-qt
R=app/remote_ultra
bad=0
mutate() { # name, file, sed
  cp "$2" /tmp/orig
  sed -i "$3" "$2"
  cmp -s "$2" /tmp/orig && { echo "MUTATION $1: sed changed nothing"; bad=1; }
  if xvfb-run -a bash tests/remote_ultra/run.sh > /tmp/mut.log 2>&1; then echo "MUTATION $1: NOT CAUGHT"; bad=1
  else echo "MUTATION $1:"; grep -E '^FAIL!|error:' /tmp/mut.log | sort -u | head -8; grep -q '^FAIL!' /tmp/mut.log || { bad=1; tail -20 /tmp/mut.log; }; fi
  cp /tmp/orig "$2"
}
I=$R/settingsimport.cpp
mutate no-import $I 's/ours.setValue(key, stock.value(key));//'
mutate no-mark $I 's/ours.setValue(UNFINISHED, true);//'
mutate always $I 's/return ours.contains(UNFINISHED).*/return true;/'
mutate no-clear $I 's/ours.remove(key);//'
mutate mark-after-failure $I 's/^    ours.remove(UNFINISHED);/    if (ours.status() == QSettings::NoError) ours.remove(UNFINISHED);/'
mutate native-format $I 's/QSettings::defaultFormat()/QSettings::NativeFormat/'
mutate open-permissions $I 's/umask(077)/umask(022)/'
mutate case-endings $R/brand.cpp 's/\\\\p{Latin}\*//'
mutate eats-japanese $R/brand.cpp 's/\\\\p{Latin}\*/\\\\p{L}*/'
mutate no-exceptions $R/brand.cpp 's/ || meansStock(source)//'
mutate skipped-when-empty $R/brand.cpp 's/return false; \/\/ Qt skips.*/return true;/'
mutate any-folder $R/product.cpp 's/!service.startsWith(.*$/false) {/'
mutate any-unit $R/product.cpp 's/!unitPath.startsWith([^|]*||/false ||/'
mutate any-linux-client $R/product.cpp 's/!clientDir.startsWith([^|]*||/false ||/'
echo "== screenshots"
sudo apt-get install -y xdotool imagemagick > /dev/null
slug=$(jq -r .slug ../packaging/brand.json)
mkdir -p /tmp/shots /tmp/x && cp build/installer-release/Moonlight-*.AppImage /tmp/x/a && chmod +x /tmp/x/a
(cd /tmp/x && ./a --appimage-extract > /dev/null)
sudo mv /tmp/x/squashfs-root "/opt/$slug" && sudo chmod -R a+rX "/opt/$slug"
sudo install -m 755 /bin/true /usr/bin/sunshine
# A disposable runner without a user session: a stand-in that finds our package's unit
printf '#!/bin/sh\necho "$@" >> /tmp/shots/systemctl.txt\n[ "$2" = show ] && echo /usr/lib/systemd/user/x.service\nexit 0\n' > /tmp/x/systemctl
sudo install -m 755 /tmp/x/systemctl /usr/bin/systemctl
cat > /tmp/shoot.sh <<S
"/opt/$slug/AppRun" > /tmp/shots/client.log 2>&1 &
shot() { import -window root /tmp/shots/\$1.png; }
sleep 12; shot 1-start
xdotool mousemove 853 353 click 1; sleep 2
W=\$(xdotool search --name . | tail -1); xdotool search --name . getwindowname %@ || true
xdotool mousemove 1085 30; sleep 2; shot 2-hover
xdotool click 1; sleep 45; shot 2b-no-host; xdotool key Escape; sleep 1
xdotool mousemove 1250 30 click 1; sleep 4; shot 3-settings
xdotool mousemove 1085 30; sleep 2; shot 4-hover
xdotool click 1; sleep 3; shot 5-about
kill %1
S
timeout 150 xvfb-run -a -s '-screen 0 1280x600x24' bash /tmp/shoot.sh
"/opt/$slug/AppRun" --help > /tmp/shots/help.txt 2>&1 || true
head -12 /tmp/shots/help.txt; grep -iE "qml|warn|copied" /tmp/shots/client.log | head -20
ls -la "$HOME/.config" | head -30; find "$HOME/.config" -iname '*ultra*' -exec ls -la {} +
exit $bad
