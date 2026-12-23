#!/usr/bin/env bash
# TEMPORARY: each test fails without its code, and what the dialogs look like
set -u
mkdir -p /tmp/shots /tmp/site
R=moonlight-qt/app/remote_ultra
bad=0
mutate() { # name, file, sed
  cp "$2" /tmp/orig
  sed -i "$3" "$2"
  cmp -s "$2" /tmp/orig && { echo "MUTATION $1: sed changed nothing"; bad=1; }
  if xvfb-run -a bash moonlight-qt/tests/remote_ultra/run.sh > /tmp/mut.log 2>&1; then echo "MUTATION $1: NOT CAUGHT"; bad=1
  else echo "MUTATION $1:"; grep -E '^FAIL!|error:' /tmp/mut.log | sort -u | head -8; grep -q '^FAIL!' /tmp/mut.log || { bad=1; tail -20 /tmp/mut.log; }; fi
  cp /tmp/orig "$2"
}
F=$R/updatefeed.cpp; U=$R/updater.cpp
mutate unsigned $F 's/if (std::none_of/if (false \&\& std::none_of/'
mutate same-version $F 's/(update.version) <= /(update.version) < /'
mutate other-product $F 's/values\["product"\].toString() != Brand::value("id")/false/'
mutate alike-site $F "s/startsWith(homepage + '\/')/startsWith(homepage)/"
mutate neighbour $F 's/.adjusted(QUrl::NormalizePathSegments)//'
mutate any-hash $F 's/ \&\& hash.result() == sha256//'
mutate every-time $U 's/(last <= now .*$/false) {/'
mutate ignores-switch $U 's/!StreamingPreferences::get()->checkForUpdates || !Internet::allowed()/false/'
mutate during-control $U 's/if (streaming || m_Canceled || !m_Config.start/if (m_Canceled || !m_Config.start/'
mutate hanging-host $U 's/reply->error() == QNetworkReply::OperationCanceledError || reply->error() == QNetworkReply::TimeoutError ||/false ||/'
mutate follows-redirect $U 's/QNetworkRequest::ManualRedirectPolicy/QNetworkRequest::NoLessSafeRedirectPolicy/'
mutate monitors-alone $U 's/ || answer.contains("<RuStreaming>1")//'
mutate after-cancel $U 's/^    m_Canceled = true;//'

echo '== the real dialogs, with a throwaway key and a local site'
sudo apt-get install -y xdotool imagemagick > /dev/null
export SITE=http://127.0.0.1:8123/ours UPDATE_KEY
UPDATE_KEY=$(openssl genpkey -algorithm ed25519)
public=$(openssl pkey -pubout -outform DER <<< "$UPDATE_KEY" | tail -c 32 | base64)
jq --arg k "$public" '.publicKeys = [$k]' packaging/updates.json > /tmp/u && cp /tmp/u packaging/updates.json
jq --arg h "$SITE" '.homepage = $h' packaging/brand.json > /tmp/b && cp /tmp/b packaging/brand.json
head -c 3000000 /dev/urandom > /tmp/site/new.msi
packaging/sign-update.sh /tmp/site/new.msi && cat /tmp/site/*.json
echo 0.0.1 > moonlight-qt/app/version.txt
sed -i 's/^#if defined(Q_OS_WIN32) \&\& defined(Q_PROCESSOR_X86_64) \&\& defined(VERSION_STR)/#if 1/' $U
sed -i 's/if (isInstalledByUs()) {/if (true) {/' $U
sed -i 's/^    NavigableMessageDialog {\r\?$/&/; 0,/    Connections {/s//    Timer { running: offerDialog.visible; interval: 8000; onTriggered: offerDialog.accept() }\n\n    Connections {/' $R/UpdateDialog.qml
cat > /tmp/serve.py <<'S'
import http.server, os, time
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        p = '/tmp/site/' + os.path.basename(self.path)
        if not os.path.exists(p): self.send_error(404); return
        d = open(p, 'rb').read()
        self.send_response(200); self.send_header('Content-Length', str(len(d))); self.end_headers()
        for i in range(0, len(d), 300000):
            self.wfile.write(d[i:i+300000]); self.wfile.flush()
            if p.endswith('.msi'): time.sleep(1)
http.server.ThreadingHTTPServer(('127.0.0.1', 8123), H).serve_forever()
S
python3 /tmp/serve.py > /tmp/shots/server.log 2>&1 &
export LDAI_RUNTIME_FILE="$RUNNER_TEMP/bin/runtime-x86_64" APPIMAGE_EXTRACT_AND_RUN=1
(cd moonlight-qt && PATH="$RUNNER_TEMP/bin:$PATH" bash scripts/build-appimage.sh > /tmp/build.log 2>&1) || { tail -40 /tmp/build.log; exit 1; }
mkdir /tmp/x && cp moonlight-qt/build/installer-release/Moonlight-*.AppImage /tmp/x/a && chmod +x /tmp/x/a && (cd /tmp/x && ./a --appimage-extract > /dev/null)
cat > /tmp/shoot.sh <<'S'
/tmp/x/squashfs-root/AppRun > /tmp/shots/client.log 2>&1 &
shot() { import -window root /tmp/shots/$1.png; }
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do sleep 3; shot $(printf %02d $i); [ $i = 9 ] && xdotool key Return; done
xdotool mousemove 1250 30 click 1; sleep 3; shot settings
kill %1
S
timeout 200 xvfb-run -a -s '-screen 0 1280x600x24' bash /tmp/shoot.sh
grep -iE "qml|update|warn" /tmp/shots/client.log | head -30; cat /tmp/shots/server.log
exit $bad
