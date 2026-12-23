#!/usr/bin/env bash
# Builds and runs the client's unit tests. Needs qmake on PATH and, on macOS, the dependencies in libs/.
set -e
tests=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$tests/../../build/tests"
cd "$tests/../../build/tests"
# On Linux `qmake` can be Qt 5's
"$(command -v qmake6 || command -v qmake)" "$tests/remote_ultra.pro" CONFIG+=release
make -j4
# macOS: the prebuilt libraries name a path inside an app bundle, which the tests lack
DYLD_LIBRARY_PATH="$tests/../../libs/mac/lib" ./tst_remote_ultra "$@"
