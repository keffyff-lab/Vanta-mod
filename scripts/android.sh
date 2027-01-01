#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to NDK 29.0.14206865}"
: "${GEODE_SDK:?Set GEODE_SDK to Geode 5.11.2}"
: "${GEODE_BINDINGS_REPO_PATH:?Set GEODE_BINDINGS_REPO_PATH to the pinned bindings checkout}"
grep -qx '5.11.2' "$GEODE_SDK/VERSION"
g++ -std=c++20 -Wall -Wextra -Werror tests/practice.cpp -o ./build-practice-test.out
./build-practice-test.out
mkdir -p build-dist
for bits in 64 32; do
    abi=arm64-v8a
    if [[ $bits == 32 ]]; then abi=armeabi-v7a; fi
    dir=build-arm$bits
    cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DGEODE_TARGET_PLATFORM=Android$bits -DANDROID_ABI="$abi" \
        -DANDROID_PLATFORM=android-23 -DANDROID_STL=c++_shared \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
        -DGEODE_DONT_INSTALL_MODS=ON
    cmake --build "$dir" --parallel "${JOBS:-2}"
    unzip -p "$dir/keffyff.vanta.geode" "keffyff.vanta.android$bits.so" > "build-dist/keffyff.vanta.android$bits.so"
done
geode package new . --binary build-dist/*.so --output build-dist/keffyff.vanta.geode
python3 tests/package_check.py build-dist/keffyff.vanta.geode
