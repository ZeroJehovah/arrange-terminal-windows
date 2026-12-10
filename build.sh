#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TOOLCHAIN_ROOT="${MINGW_ROOT:-${HOME}/arrange-toolchain/root}"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
CXX="${TOOLCHAIN_ROOT}/usr/bin/x86_64-w64-mingw32-g++-posix"
WINDRES="${TOOLCHAIN_ROOT}/usr/bin/x86_64-w64-mingw32-windres"
RESOURCE_OBJ="${BUILD_DIR}/ArrangeTerminalWindows-resource.o"
OUTPUT="${BUILD_DIR}/ArrangeTerminalWindows.exe"

if [[ ! -x "${CXX}" ]]; then
  echo "Missing MinGW-w64 compiler: ${CXX}" >&2
  exit 1
fi
if [[ ! -x "${WINDRES}" ]]; then
  echo "Missing MinGW-w64 resource compiler: ${WINDRES}" >&2
  exit 1
fi

mkdir -p "${BUILD_DIR}"
(
  cd "${ROOT_DIR}/resources"
  "${WINDRES}" ArrangeTerminalWindows.rc -O coff -o "${RESOURCE_OBJ}"
)

"${CXX}" \
  --sysroot="${TOOLCHAIN_ROOT}" \
  -std=c++17 -municode -mwindows -O2 -s \
  -finput-charset=UTF-8 -fexec-charset=UTF-8 \
  -B"${TOOLCHAIN_ROOT}/usr/lib/gcc/x86_64-w64-mingw32/13-posix/" \
  -B"${TOOLCHAIN_ROOT}/usr/x86_64-w64-mingw32/bin/" \
  -B"${TOOLCHAIN_ROOT}/usr/bin/" \
  "${ROOT_DIR}/src/ArrangeTerminalWindows.cpp" "${RESOURCE_OBJ}" \
  -o "${OUTPUT}" \
  -static -static-libgcc -static-libstdc++ \
  -lole32 -loleaut32 -luuid -ldwmapi -lshell32 -luser32 -lgdi32

file "${OUTPUT}"
ls -lh "${OUTPUT}"
