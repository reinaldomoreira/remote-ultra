#!/usr/bin/env bash
# Builds and runs the client's unit tests. Needs qmake on PATH and, on macOS, the dependencies in libs/.
set -e
tests=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$tests/../../build/tests"
cd "$tests/../../build/tests"
# On Linux `qmake` can be Qt 5's
"$(command -v qmake6 || command -v qmake)" "$tests/remote_ultra.pro" CONFIG+=release
make -j4
if [ "$(uname)" = Darwin ]; then
    # They look for each other, and the tests for them, in the folder that the app has them in
    mkdir -p ../Frameworks
    cp "$tests"/../../libs/mac/lib/{libssl.3,libcrypto.3,libopus.0}.dylib ../Frameworks/
    # Qt looks for OpenSSL in the Frameworks folder of an app only, and the tests are none
    export DYLD_LIBRARY_PATH="$PWD/../Frameworks"
fi
./tst_remote_ultra "$@"
