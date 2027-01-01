#!/bin/sh
# The tests, on the host: they build the program for x86_64 and run it there, and leave pictures of the home screen.
#
# Runs in the image from Dockerfile, with the repository mounted at /work. The engine comes from the same place
# build.sh takes it.
set -e

repo="${REPO:-/work}"
source="$repo/gcbuilder/source"
build="$repo/.build-tests"

engine="${ENGINE:-$repo/.engine/gekko-recomp}"
if [ ! -d "$engine/.git" ] && [ -d "$source/engine/.git" ]; then engine="$source/engine"; fi

"$source/engine.sh"
mkdir -p "$build"

run_tests() {
    ENGINE="$engine" "$source/tests/run.sh" "$build" && python3 -I "$source/tests/home.py" "$build" && python3 -I "$source/tests/home.py" "$build" rgds
}

# The tests drive the menu with taps and waits, and a busy machine can make one miss. Try again before giving up.
for try in 1 2 3; do
    if run_tests; then
        echo "The tests passed. The pictures are in $build/home"
        exit 0
    fi
    [ "$try" = 3 ] && exit 1
    echo "The tests failed. Trying again."
done
