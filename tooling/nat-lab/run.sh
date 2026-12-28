#!/usr/bin/env bash
# Checks against a real router (miniupnpd and nftables) that the host opens its ports and says the truth about them,
# and that two computers behind routers that open nothing find a direct path where there can be one.
# Everything runs in one container without a network: run.sh <test_sunshine> [row...]. The rows are in lab.mjs.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
binary=$(realpath "$1")
shift
libs=$(mktemp -d)
trap 'rm -rf "$libs"' EXIT
# The image's own libraries are not the ones that the binary was built with
ldd "$binary" | grep -o '/[^ ]*' | xargs cp -Lt "$libs"
for try in 1 2 3; do
  timeout 200 docker build --tag remote-ultra-nat-lab "$here" && break
  [ "$try" -lt 3 ] || exit 1
done
# The capabilities and options are for network namespaces and their settings
timeout 300 docker run --rm --init --network none --cap-add NET_ADMIN --cap-add SYS_ADMIN \
  --security-opt apparmor=unconfined --security-opt systempaths=unconfined \
  -v "$binary:/test_sunshine:ro" -v "$libs:/libs:ro" -v "$here/lab.mjs:/lab.mjs:ro" remote-ultra-nat-lab node /lab.mjs "$@"
