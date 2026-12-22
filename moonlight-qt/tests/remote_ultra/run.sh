#!/usr/bin/env bash
# Builds and runs the client's unit tests. Needs qmake on PATH and, on macOS, the dependencies in libs/.
set -e
tests=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$tests/../../build/tests"
cd "$tests/../../build/tests"
# On Linux `qmake` can be Qt 5's
"$(command -v qmake6 || command -v qmake)" "$tests/remote_ultra.pro" CONFIG+=release
make -j4
./tst_remote_ultra "$@"
