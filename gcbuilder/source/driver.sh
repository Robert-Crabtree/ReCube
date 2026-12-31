#!/bin/sh
# Builds ReCube's graphics driver (driver/README.txt) into gcbuilder/driver. Runs in the image from Dockerfile, with the
# repository mounted at /work. Mesa is fetched from its mirror on GitHub and kept in .driver.
set -e

repo="${REPO:-/work}"
source="$repo/gcbuilder/source"
work="$repo/.driver"
out="$repo/gcbuilder/driver"
commit=742a20f48c59e8649533c84c4d49dd95b403f5da # mesa-25.0.7

# The same input was built before.
key=$(cat "$source/driver.sh" "$source/driver/mesa.patch" "$source/driver/games.profdata.xz" | sha256sum | cut -c1-16)
if [ "$(cat "$work/done" 2>/dev/null)" = "$key" ] && [ -d "$work/driver" ]; then
    rm -rf "$out"; cp -a "$work/driver" "$out"
    echo "The driver is built already"
    exit 0
fi

mkdir -p "$work"
if [ ! -d "$work/mesa/.git" ]; then
    echo "Fetching Mesa"
    git clone -q --depth 1 --branch mesa-25.0.7 https://github.com/chaotic-cx/mesa-mirror "$work/mesa"
    [ "$(git -C "$work/mesa" rev-parse HEAD)" = "$commit" ] || { echo "This is not Mesa 25.0.7"; rm -rf "$work/mesa"; exit 1; }
fi
git -C "$work/mesa" checkout -q -f
patch -s -p1 -d "$work/mesa" -i "$source/driver/mesa.patch"
python3 -c 'import lzma, sys; open(sys.argv[2], "wb").write(lzma.open(sys.argv[1]).read())' \
    "$source/driver/games.profdata.xz" "$work/games.profdata"

# The profile knows functions by their path from the build folder, so mesa and build stay side by side.
flags="'-mcpu=cortex-a55', '-fprofile-instr-use=$work/games.profdata', '-Wno-profile-instr-out-of-date',
    '-Wno-profile-instr-unprofiled', '-Wno-backend-plugin', '-ffunction-sections', '-fdata-sections'"
cat > "$work/cross.ini" <<END
[binaries]
c = ['clang', '--target=aarch64-linux-gnu']
cpp = ['clang++', '--target=aarch64-linux-gnu']
ar = '$(command -v llvm-ar || ls /usr/bin/llvm-ar-* | head -n 1)'
strip = 'aarch64-linux-gnu-strip'
pkg-config = 'pkg-config'
[built-in options]
c_args = [$flags]
cpp_args = [$flags]
c_link_args = ['-fuse-ld=lld', '-Wl,--gc-sections']
cpp_link_args = ['-fuse-ld=lld', '-Wl,--gc-sections', '-static-libstdc++', '-static-libgcc']
[properties]
pkg_config_libdir = '/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig'
needs_exe_wrapper = true
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'cortex-a55'
endian = 'little'
END

# BananaOS's options (buildroot/package/mesa3d-panfrost), and optimising as a whole.
rm -rf "$work/build"
cd "$work/mesa"
meson setup "$work/build" . --cross-file "$work/cross.ini" \
    -Dbuildtype=release -Db_ndebug=true -Db_lto=true -Db_lto_mode=thin \
    -Dgallium-drivers=panfrost -Dvulkan-drivers= -Dplatforms= -Dllvm=disabled -Dglx=disabled -Dglvnd=disabled \
    -Degl=enabled -Dgbm=enabled -Dopengl=true -Dgles1=disabled -Dgles2=enabled -Dshared-glapi=enabled \
    -Dgallium-va=disabled -Dgallium-vdpau=disabled -Dgallium-xa=disabled -Dgallium-nine=false -Dgallium-opencl=disabled \
    -Dgallium-rusticl=false -Dmicrosoft-clc=disabled -Dvideo-codecs= -Dxmlconfig=disabled -Dexpat=disabled \
    -Dzstd=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled -Dbuild-tests=false -Dtools= \
    > "$work/setup.log" || { tail -n 40 "$work/setup.log"; exit 1; }
ninja -C "$work/build" > "$work/build.log" || { tail -n 40 "$work/build.log"; exit 1; }

version=$(cat "$work/mesa/VERSION")
rm -rf "$work/driver" "$work/symbols" "$out"
mkdir -p "$work/driver/gbm" "$work/symbols"
cd "$work/build/src"
cp -L "gallium/targets/dri/libgallium-$version.so" egl/libEGL.so.1 gbm/libgbm.so.1 mapi/es2api/libGLESv2.so.2 "$work/driver/"
cp -L gbm/backends/dri/dri_gbm.so "$work/driver/gbm/"
cp "$work/driver/libgallium-$version.so" "$work/symbols/" # to read "hot:" lines of a log with
aarch64-linux-gnu-strip "$work"/driver/*.so* "$work"/driver/gbm/*.so
cp "$source/driver/LICENSE-pocket-native.txt" "$work/mesa/docs/license.rst" "$work/mesa/licenses/MIT" "$work/driver/"

# The handheld has libc, libm, libdrm and libz of its own; nothing else may be needed.
for f in "$work"/driver/*.so* "$work"/driver/gbm/*.so; do
    for need in $(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
        case "$need" in
            libc.so.6 | libm.so.6 | libdrm.so.2 | libz.so.1 | ld-linux-aarch64.so.1) ;;
            *) [ -e "$work/driver/$need" ] || { echo "$f needs $need"; exit 1; } ;;
        esac
    done
done
echo "$version" > "$work/driver/version"
echo "$key" > "$work/done"
cp -a "$work/driver" "$out"
echo "Built $out ($version)"
