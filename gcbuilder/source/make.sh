#!/bin/sh
# The process: the image from Dockerfile is the environment, and this runs the steps in it.
#
# Usage: make.sh [build|driver|test|package|check|all]
#   build    builds the program (gcbuilder/gcbuilder)
#   driver   builds ReCube's graphics driver (gcbuilder/driver)
#   test     runs the tests, and leaves pictures of the home screen in .build-tests/home
#   package  makes the release zip in release/
#   check    checks the release the way BananaOS reads it
#   all      builds the program and the driver, makes the release and checks it (the default)
#
# The repository is mounted in the image, so what the steps write is here. The engine is kept in .engine, beside
# the repository, and is fetched only once.
set -e

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
image="${IMAGE:-recube-toolchain}"
step="${1:-all}"

docker build -t "$image" "$here"

run() {
    script="$1"
    shift
    docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$repo:/work" -w /work "$image" \
        "/work/gcbuilder/source/$script" "$@"
}

release() {
    echo "release/$(ls "$repo/release" | grep '\.zip$' | head -1)"
}

case "$step" in
    build) run build.sh ;;
    driver) run driver.sh ;;
    test) run test.sh ;;
    package) run package.sh ;;
    check) run check-release.sh "$(release)" ;;
    all)
        run build.sh
        run driver.sh
        run package.sh
        run check-release.sh "$(release)"
        ;;
    *)
        echo "Usage: $0 [build|driver|test|package|check|all]"
        exit 1
        ;;
esac
