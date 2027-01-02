# shellcheck shell=bash
# What our packages must do on every distribution, sourced by the test of each: /packaging is this repository's folder.
# It needs curl, desktop-file-utils, jq, openssl, procps and runuser; `check_client` also xvfb-run.
slug=$(jq -r .slug /packaging/brand.json)
id=$(jq -r .id /packaging/brand.json)
name=$(jq -r .name /packaging/brand.json)
step() { echo "== $*"; }
fail() {
  echo "FAIL: $*"
  exit 1
}
useradd -m tester
as_tester() { runuser -u tester -- env HOME=/home/tester "$@"; }

config=/home/tester/.config/sunshine
stock_client="/home/tester/.config/Moonlight Game Streaming Project"
client="/home/tester/.config/$name/$name.conf"
# The installed host starts with the tester's folder, and still knows the login, the setting and the device
check_host() {
  local answer='' host=''
  for _ in $(seq 150); do
    if ! kill -0 "$host" 2> /dev/null; then
      # Stock Sunshine crashes in about 4% of its starts without a display. Started again, as its service does
      [ -z "$host" ] || [ "${1:-}" = stock ] || {
        tail -n 40 /tmp/host.log
        fail 'the host stopped at its start'
      }
      as_tester sunshine > /tmp/host.log 2>&1 &
      host=$!
    fi
    answer=$(curl -sfku e2e:e2e https://127.0.0.1:47990/api/clients/list) && break
    sleep 0.2
  done
  jq -e '.named_certs[] | select(.name == "Paired phone")' <<< "$answer" > /dev/null || {
    tail -n 40 /tmp/host.log
    fail "the host lost its login or its paired device: $answer"
  }
  curl -sku e2e:e2e https://127.0.0.1:47990/api/config | jq -e '.sunshine_name == "Before"' > /dev/null || fail 'the host lost its settings'
  pkill -x sunshine
  wait || true
}

# Control of this computer: only the user turns it on, in the app, which runs `systemctl --user enable`
unit=app-dev.lizardbyte.app.Sunshine.service
enabled=/home/tester/.config/systemd/user/graphical-session.target.wants/$unit
check_off() {
  local links
  [ -f "/usr/lib/systemd/user/$unit" ] || fail 'the service is missing'
  links=$(find /etc/systemd/user /usr/lib/systemd/user /home/tester/.config/systemd -type l \( -name "$unit" -o -lname "*$unit" \) 2> /dev/null || true)
  [ -z "$links" ] || fail "the installation turned the host on: $links"
}
turn_on() { # what systemctl does, which has no session here
  as_tester mkdir -p "$(dirname "$enabled")"
  as_tester ln -s "/usr/lib/systemd/user/$unit" "$enabled"
}
check_on() {
  [ -L "$enabled" ] && [ -f "$enabled" ] || fail 'the host is no longer on'
}

# The host loads the library while it runs, and only logs an error without it
check_discovery() {
  [[ $(ldconfig -p) == *libavahi-client.so.3* ]] && command -v avahi-daemon > /dev/null || fail 'the host can not be found on the network'
}

# With stock Sunshine installed: a setting, a login and a paired device, and a setting of stock Moonlight
prepare_stock() {
  as_tester mkdir -p "$config" "$stock_client"
  echo 'sunshine_name = Before' > "$config/sunshine.conf"
  printf '[General]\nwidth=1234\n' > "$stock_client/Moonlight.conf"
  chown -R tester: /home/tester/.config
  as_tester sunshine --creds e2e e2e > /dev/null
  openssl req -x509 -newkey rsa:2048 -nodes -keyout /dev/null -subj '/CN=NVIDIA GameStream Client' -days 30 -out /tmp/phone.pem 2> /dev/null
  jq --rawfile cert /tmp/phone.pem \
    '.root.uniqueid = "11111111-2222-3333-4444-555555555555" | .root.named_devices = [{name: "Paired phone", cert: $cert, uuid: "66666666-7777-8888-9999-000000000000"}]' \
    "$config/sunshine_state.json" > /tmp/state.json
  cat /tmp/state.json > "$config/sunshine_state.json"
  check_host stock
}

# Before xvfb is there: it brings libraries that this must miss if our package forgot them
check_libraries() {
  local missing
  missing=$(find "/opt/$slug" -type f \( -name '*.so*' -o -perm -100 \) -exec ldd {} + 2> /dev/null | grep 'not found' | sort -u || true)
  [ -z "$missing" ] || fail "$missing"
}

# The client takes over stock Moonlight's settings, once
start_client() { # no host answers: it reads its settings, gives up and ends
  as_tester timeout 60 xvfb-run -a "$slug" list 127.0.0.1 > /tmp/client.log 2>&1 || true
  grep -q 'Failed to connect to 127.0.0.1' /tmp/client.log || {
    tail -n 40 /tmp/client.log
    fail 'the client did not start'
  }
}
expect_width() {
  grep -qx "width=$1" "$client" || {
    tail -n 40 /tmp/client.log
    fail "$2: $(grep width "$client" || true)"
  }
}
# A link opens the client, once invitations have a page
links=/usr/share/applications/$id.invite.desktop
check_links() {
  if [ -z "$(jq -r .invitePage /packaging/brand.json)" ]; then
    [ ! -e "$links" ] || fail 'invitation links are registered without a page'
    return
  fi
  desktop-file-validate "$links"
  grep -qx "MimeType=x-scheme-handler/$(jq -r .scheme /packaging/brand.json);" "$links" || fail 'invitation links do not open the client'
  ! as_tester "$slug" invite --version 2> /dev/null || fail 'the client took an option as an invitation'
}
check_client() {
  as_tester xvfb-run -a "$slug" --version
  start_client
  expect_width 1234 'the client did not take over the settings'
  sed -i 's/^width=.*/width=1111/' "$client"
  sed -i 's/^width=.*/width=4321/' "$stock_client/Moonlight.conf"
  start_client
  expect_width 1111 'the client took over the settings again'
  grep -qx width=4321 "$stock_client/Moonlight.conf" || fail "the client changed stock Moonlight's settings"
  desktop-file-validate "/usr/share/applications/$id.desktop"
  check_links
}

# After the removal
check_removed() {
  local left
  for left in "/opt/$slug" "/usr/bin/$slug" /usr/bin/sunshine "/usr/share/applications/$id.desktop" "$links"; do
    [ ! -e "$left" ] || fail "$left is left"
  done
  grep -q Before "$config/sunshine.conf" || fail 'the settings of the host are gone'
  grep -q 'Paired phone' "$config/sunshine_state.json" || fail 'the paired devices are gone'
  [ -f "$client" ] || fail 'the settings of the client are gone'
  [ -f "$stock_client/Moonlight.conf" ] || fail "stock Moonlight's settings are gone"
}
