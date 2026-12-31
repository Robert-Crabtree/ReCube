#!/bin/sh
# Which driver a start takes, and that one without a picture gives way. Usage: tests/driver.sh FOLDER, with test in it.
cd "$1" || exit 1
rm -rf conf driver sys; mkdir -p conf sys/card0/device sys/card1/device; unset LD_LIBRARY_PATH GBM_BACKENDS_PATH RECUBE_DRIVER
export RECUBE_SYS_DRM="$PWD/sys"
ln -s ../../../bus/platform/drivers/rockchip-drm sys/card0/device/driver
own() { echo "$out" | grep -q "^Graphics driver: ReCube's, 7$" && echo "$out" | grep -qF "$PWD/driver|$PWD/driver/gbm"; }
system() { echo "$out" | grep -q "^Graphics driver: BananaOS's, $1" && echo "$out" | grep -q '^|$'; }
check() { "$@" || { echo "FAILED: $what: $out"; exit 1; }; }
what="no driver folder"; out=$(./test 1); check system "ReCube's is not there"
mkdir driver; echo 7 > driver/version
what="another chip"; out=$(./test 1); check system "ReCube's is for another chip"
ln -s ../../../bus/platform/drivers/panfrost sys/card1/device/driver
what="not wanted"; out=$(./test 0); check system "chosen"
[ ! -e conf/driver ] || { echo "FAILED: a mark without a start"; exit 1; }
what="a start with pictures"; out=$(./test 1 works); check own; check grep -qx "works 7" conf/driver
what="again"; out=$(LD_LIBRARY_PATH=/x ./test 1); check grep -qx "starting 7" conf/driver
echo "$out" | grep -qF "$PWD/driver:/x|" || { echo "FAILED: the old path is lost"; exit 1; }
what="after no picture"; out=$(./test 1); check system "no picture came up"; check grep -qx "failed 7" conf/driver
what="and later"; out=$(./test 1); check system "ReCube's failed before"
echo 8 > driver/version
what="a new driver"; out=$(./test 1 works); check grep -qx "works 8" conf/driver
echo "failed 8" > conf/driver
what="chosen again"; ./test 0 forget > /dev/null; out=$(./test 1 works); check grep -qx "works 8" conf/driver
what="a crash at once"; ./test 1 works trouble > /dev/null; check grep -qx "failed 8" conf/driver; out=$(./test 1); check system "ReCube's failed before"
what="the game's own fault"; ./test 1 trouble > /dev/null; [ ! -e conf/driver ] || { echo "FAILED: $what"; exit 1; }
what="not the game's fault"; ./test 1 works trouble > /dev/null; ./test 1 proven trouble > /dev/null; check grep -qx "failed 8" conf/driver
rm conf/driver; what="a crash later"; ./test 1 works proven trouble > /dev/null; check grep -qx "proven 8" conf/driver
what="a crash at once in another game"; ./test 1 works trouble > /dev/null; check grep -qx "proven 8" conf/driver
what="no picture any more"; ./test 1 > /dev/null; check grep -qx "again 8" conf/driver; out=$(./test 1); check system "no picture came up"
echo "driver: ok"
