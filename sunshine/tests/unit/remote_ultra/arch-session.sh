# Sourced by kwin-session.sh and gnome-session.sh: runs them inside a throwaway Arch Linux container (Docker needed).
# Their desktops are newer than what the supported Ubuntu releases ship, so the test binary built there runs in Arch
# with its own loader and libraries. Image and packages are of one fixed day; tooling/kde-session.sh reads both here.
# shellcheck shell=bash

# Goes on only as an ordinary user inside the container, in a session bus of its own.
# enter_arch <stage> <packages> [docker option...]; the function `prepare` runs as root before.
plugins=() # libraries that the test binary loads by itself
enter_arch() {
  local stage=$1 packages=$2
  shift 2
  if [ "$stage" != inside ]; then
    local tests here libs
    here=$(cd "$(dirname "$0")" && pwd)
    tests=$(cd "$here/../../../build/tests" && pwd)
    libs=$(mktemp -d)
    # shellcheck disable=SC2064 # the variable is gone by then
    trap "rm -rf '$libs'" EXIT
    {
      ldd "$tests/test_sunshine" "${plugins[@]}"
      printf ' %s\n' "${plugins[@]}"
    } | grep -o '[[:space:]]/[^ ]*' | sort -u | xargs -n 1 cp -Lt "$libs" # one by one: some come twice, by two paths
    chmod 755 "$libs"
    docker run --rm "$@" -v "$tests:/tests:ro" -v "$libs:/libs:ro" -v "$here:/scripts:ro" \
      archlinux:base-20261220.0.641360@sha256:ff915a70e9b20e35d4bd0b596df4d5955ad252c3df03b9fcc8f71890ea5ae334 \
      bash "/scripts/$(basename "$0")" inside
    exit
  fi

  if [ "$(id -u)" = 0 ]; then
    # shellcheck disable=SC2016 # pacman expands these
    echo 'Server = https://archive.archlinux.org/repos/2026/12/20/$repo/os/$arch' > /etc/pacman.d/mirrorlist
    # The archive stalls at times; what was downloaded stays, so another try goes on from there
    for try in 1 2 3; do
      # shellcheck disable=SC2086 # a list
      pacman -Syu --noconfirm --needed $packages > /tmp/pacman.log 2>&1 && break
      if [ "$try" = 3 ]; then
        cat /tmp/pacman.log
        exit 1
      fi
      sleep 10
    done
    prepare
    useradd -m tester # desktops refuse to run as root
    install -d -o tester -m 700 /run/user/1000
    exec runuser -u tester -- dbus-run-session bash "$0" inside
  fi

  export XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-test LIBGL_ALWAYS_SOFTWARE=1
  export GCOV_PREFIX=/tmp/gcov # the build directory the coverage counters go to does not exist here
  trap 'kill $(jobs -p) 2> /dev/null || true' EXIT
  mkdir /tmp/run
  cd /tmp/run
}

wait_for() {
  for _ in $(seq 100); do
    "$@" > /dev/null 2>&1 && return
    sleep 0.2
  done
  echo "Gave up waiting for: $*"
  tail -n 100 /tmp/desktop.log
  exit 1
}

start_pipewire() {
  pipewire > /tmp/pipewire.log 2>&1 &
  wait_for test -S "$XDG_RUNTIME_DIR/pipewire-0"
  wireplumber > /tmp/wireplumber.log 2>&1 &
}

# Each filter in a process of its own; a filter without tests and a skipped test are failures.
loader=(/libs/ld-linux-x86-64.so.2 --library-path /libs)
run_tests() {
  for filter in "$@"; do
    "${loader[@]}" /tests/test_sunshine --gtest_color=yes --gtest_filter="$filter" | tee -a out.log || {
      tail -n 30 /tmp/desktop.log
      exit 1
    }
  done
  if grep -E 'SKIPPED|PASSED.*[^0-9]0 tests' out.log; then
    echo "Session tests did not run"
    exit 1
  fi
}
