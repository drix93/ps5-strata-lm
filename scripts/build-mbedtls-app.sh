#!/usr/bin/env bash
# Builds mbedTLS 3.6.7 static libraries for the native PS5 title into
# .deps/mbedtls-app using ps5/app/toolchain.cmake (separate from the payload
# build in .deps/mbedtls-ps5).
set -euo pipefail

VERSION=3.6.7
SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
deps="$root/.deps"
tarball="$deps/mbedtls-$VERSION.tar.bz2"
src="$deps/mbedtls-$VERSION-app"
build="$deps/mbedtls-app-build"
out="$deps/mbedtls-app"

if [ -f "$out/lib/libmbedtls.a" ] && [ -f "$out/lib/libmbedx509.a" ] && [ -f "$out/lib/libmbedcrypto.a" ]; then
    echo "build-mbedtls-app: reusing $out"
    exit 0
fi

if [ -z "${PS5_PAYLOAD_SDK:-}" ] || [ ! -d "$PS5_PAYLOAD_SDK" ]; then
    echo "build-mbedtls-app: PS5_PAYLOAD_SDK must point to the native title SDK" >&2
    exit 2
fi
if [ -z "${PS5_VULKAN_ROOT:-}" ] || [ ! -d "$PS5_VULKAN_ROOT" ]; then
    echo "build-mbedtls-app: PS5_VULKAN_ROOT must point to PS5_Vulkan" >&2
    exit 2
fi

mkdir -p "$deps"
if [ ! -f "$tarball" ]; then
    curl -fsSL -o "$tarball.part" \
        "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$VERSION/mbedtls-$VERSION.tar.bz2"
    mv "$tarball.part" "$tarball"
fi
if command -v sha256sum >/dev/null; then
    actual=$(sha256sum "$tarball" | cut -d' ' -f1)
else
    actual=$(shasum -a 256 "$tarball" | cut -d' ' -f1)
fi
[ "$actual" = "$SHA256" ] || { echo "build-mbedtls-app: checksum mismatch" >&2; exit 1; }

rm -rf "$src" "$build" "$out"
mkdir -p "$src"
tar xjf "$tarball" --strip-components=1 -C "$src"

# Native titles link mbedTLS with pthreads (12 parallel workers), hardware
# entropy from libSceNet (mbedtls_hardware_poll in ps5/app/fast_http.cpp),
# and no mbedTLS net/timing/fs_io helpers (sockets and PEM trust store are
# supplied directly in memory).
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" set MBEDTLS_THREADING_C
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" set MBEDTLS_THREADING_PTHREAD
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" set MBEDTLS_NO_PLATFORM_ENTROPY
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" set MBEDTLS_ENTROPY_HARDWARE_ALT
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" unset MBEDTLS_NET_C
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" unset MBEDTLS_TIMING_C
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" unset MBEDTLS_FS_IO
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" unset MBEDTLS_PSA_ITS_FILE_C
python3 "$src/scripts/config.py" -f "$src/include/mbedtls/mbedtls_config.h" unset MBEDTLS_PSA_CRYPTO_STORAGE_C

cmake -S "$src" -B "$build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$root/ps5/app/toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$out" \
    -DENABLE_PROGRAMS=OFF \
    -DENABLE_TESTING=OFF \
    -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
    -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
    -DMBEDTLS_FATAL_WARNINGS=OFF \
    -DCMAKE_C_FLAGS="-O2 -ffunction-sections -fdata-sections" \
    -DCMAKE_VERBOSE_MAKEFILE=OFF
cmake --build "$build"
cmake --install "$build" > /dev/null
echo "build-mbedtls-app: mbedTLS $VERSION installed in $out"
