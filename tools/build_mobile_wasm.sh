#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${1:-$ROOT_DIR/dist/native}"
WEB_PUBLIC="${2:-$ROOT_DIR/dist/wasm}"
BUILD_ROOT="$ROOT_DIR/build-mobile"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

CORE_SOURCES=(
  src/solve.cpp
  src/shortcuts.cpp
  src/history.cpp
  src/board.cpp
  src/board_block.cpp
  src/dfpn.cpp
  src/proof.cpp
  src/analysis.cpp
  src/verify.cpp
  src/retraces.cpp
  src/detour.cpp
  src/pawn_return.cpp
  src/line_bounds.cpp
  src/escape_set.cpp
  src/resistance_set.cpp
  src/split.cpp
  src/opening.cpp
  src/seed.cpp
  src/cycles.cpp
  src/lance.cpp
  src/lance_file.cpp
  src/diagonal.cpp
  src/parallel_rays.cpp
  src/rook_return.cpp
  src/gold_relay.cpp
  src/horse.cpp
  src/shuttle.cpp
)

cd "$ROOT_DIR"

compile_static_lib() {
  local name="$1"
  local cxx="$2"
  local ar="$3"
  local out_lib="$4"
  shift 4
  local flags=("$@")

  local obj_dir="$BUILD_ROOT/$name"
  rm -rf "$obj_dir"
  mkdir -p "$obj_dir" "$(dirname "$out_lib")"

  local all_sources=("${CORE_SOURCES[@]}" src/capi.cpp)
  local objs=()
  local pids=()

  for src in "${all_sources[@]}"; do
    local base
    base="$(basename "$src" .cpp)"
    local obj="$obj_dir/${base}.o"
    objs+=("$obj")
    "$cxx" -std=c++20 -O3 -DNDEBUG -Iinclude -Isrc "${flags[@]}" -c "$src" -o "$obj" &
    pids+=($!)
    if [ "${#pids[@]}" -ge "$JOBS" ]; then
      wait "${pids[0]}"
      pids=("${pids[@]:1}")
    fi
  done
  for pid in "${pids[@]}"; do
    wait "$pid"
  done

  rm -f "$out_lib"
  "$ar" rcs "$out_lib" "${objs[@]}"
}

XCODE_DEV="/Applications/Xcode.app/Contents/Developer"
if [ -d "$XCODE_DEV" ]; then
  echo "==> Building iOS device (arm64) static library"
  IOS_SDK="$(DEVELOPER_DIR="$XCODE_DEV" xcrun --sdk iphoneos --show-sdk-path)"
  IOS_CXX="$(DEVELOPER_DIR="$XCODE_DEV" xcrun --sdk iphoneos --find clang++)"
  IOS_AR="$(DEVELOPER_DIR="$XCODE_DEV" xcrun --sdk iphoneos --find ar)"
  compile_static_lib "ios-device" "$IOS_CXX" "$IOS_AR" \
    "$BUILD_ROOT/out/ios/device/libtoki.a" \
    -arch arm64 -isysroot "$IOS_SDK" -miphoneos-version-min=15.0 -fPIC

  echo "==> Building iOS simulator (arm64) static library"
  SIM_SDK="$(DEVELOPER_DIR="$XCODE_DEV" xcrun --sdk iphonesimulator --show-sdk-path)"
  compile_static_lib "ios-sim" "$IOS_CXX" "$IOS_AR" \
    "$BUILD_ROOT/out/ios/simulator/libtoki.a" \
    -arch arm64 -isysroot "$SIM_SDK" -mios-simulator-version-min=15.0 -fPIC
else
  echo "WARNING: Xcode not found at $XCODE_DEV; skipping iOS build"
fi

NDK_DIR="${ANDROID_NDK_HOME:-$(ls -d "$HOME/Library/Android/sdk/ndk/"* 2>/dev/null | tail -n 1 || true)}"
if [ -n "$NDK_DIR" ] && [ -d "$NDK_DIR" ]; then
  NDK_BIN="$(ls -d "$NDK_DIR/toolchains/llvm/prebuilt/darwin-"*/bin | head -n 1)"
  NDK_AR="$NDK_BIN/llvm-ar"

  echo "==> Building Android arm64-v8a static library"
  compile_static_lib "android-arm64-v8a" "$NDK_BIN/aarch64-linux-android26-clang++" "$NDK_AR" \
    "$BUILD_ROOT/out/android/arm64-v8a/libtoki.a" \
    -fPIC -ffunction-sections -fdata-sections

  echo "==> Building Android x86_64 static library"
  compile_static_lib "android-x86_64" "$NDK_BIN/x86_64-linux-android26-clang++" "$NDK_AR" \
    "$BUILD_ROOT/out/android/x86_64/libtoki.a" \
    -fPIC -ffunction-sections -fdata-sections
else
  echo "WARNING: Android NDK not found; skipping Android build"
fi

if command -v em++ >/dev/null 2>&1; then
  echo "==> Building WebAssembly (toki.js + toki.wasm)"
  mkdir -p "$BUILD_ROOT/out/wasm" "$BUILD_ROOT/wasm-obj"
  WASM_SOURCES=("${CORE_SOURCES[@]}" src/wasm.cpp)
  WASM_OBJS=()
  PIDS=()
  for src in "${WASM_SOURCES[@]}"; do
    base="$(basename "$src" .cpp)"
    obj="$BUILD_ROOT/wasm-obj/${base}.o"
    WASM_OBJS+=("$obj")
    em++ -std=c++20 -O3 -DNDEBUG -fexceptions -Iinclude -Isrc -c "$src" -o "$obj" &
    PIDS+=($!)
    if [ "${#PIDS[@]}" -ge "$JOBS" ]; then
      wait "${PIDS[0]}"
      PIDS=("${PIDS[@]:1}")
    fi
  done
  for pid in "${PIDS[@]}"; do
    wait "$pid"
  done

  em++ -std=c++20 -O3 -DNDEBUG -fexceptions \
    "${WASM_OBJS[@]}" \
    -sWASM=1 \
    -sMODULARIZE=1 \
    -sEXPORT_NAME=createTokiModule \
    -sENVIRONMENT=worker,node \
    -sSTACK_SIZE=16MB \
    -sINITIAL_MEMORY=96MB \
    -sALLOW_MEMORY_GROWTH=1 \
    -sMAXIMUM_MEMORY=512MB \
    -sEXPORTED_FUNCTIONS='["_toki_analyze","_toki_clear_cache","_malloc","_free"]' \
    -sEXPORTED_RUNTIME_METHODS='["ccall","cwrap","UTF8ToString","stringToUTF8","lengthBytesUTF8"]' \
    -o "$BUILD_ROOT/out/wasm/toki.js"
else
  echo "WARNING: em++ not found; skipping WebAssembly build"
fi

echo "==> Staging artifacts into $OUT_DIR and $WEB_PUBLIC"
mkdir -p "$OUT_DIR/include" \
         "$OUT_DIR/ios/device" \
         "$OUT_DIR/ios/simulator" \
         "$OUT_DIR/android/arm64-v8a" \
         "$OUT_DIR/android/x86_64" \
         "$WEB_PUBLIC"

cp "$ROOT_DIR/include/toki.h" "$OUT_DIR/include/toki.h"

if [ -f "$BUILD_ROOT/out/ios/device/libtoki.a" ]; then
  cp "$BUILD_ROOT/out/ios/device/libtoki.a" "$OUT_DIR/ios/device/libtoki.a"
  cp "$BUILD_ROOT/out/ios/simulator/libtoki.a" "$OUT_DIR/ios/simulator/libtoki.a"
  rm -rf "$OUT_DIR/ios/Toki.xcframework"
  DEVELOPER_DIR="$XCODE_DEV" xcodebuild -create-xcframework \
    -library "$OUT_DIR/ios/device/libtoki.a" -headers "$OUT_DIR/include" \
    -library "$OUT_DIR/ios/simulator/libtoki.a" -headers "$OUT_DIR/include" \
    -output "$OUT_DIR/ios/Toki.xcframework"
fi

if [ -f "$BUILD_ROOT/out/android/arm64-v8a/libtoki.a" ]; then
  cp "$BUILD_ROOT/out/android/arm64-v8a/libtoki.a" "$OUT_DIR/android/arm64-v8a/libtoki.a"
  cp "$BUILD_ROOT/out/android/x86_64/libtoki.a" "$OUT_DIR/android/x86_64/libtoki.a"
fi

if [ -f "$BUILD_ROOT/out/wasm/toki.js" ]; then
  cp "$BUILD_ROOT/out/wasm/toki.js" "$WEB_PUBLIC/toki.js"
  cp "$BUILD_ROOT/out/wasm/toki.wasm" "$WEB_PUBLIC/toki.wasm"
fi

echo "==> Done!"
