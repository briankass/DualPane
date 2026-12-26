#!/bin/sh
# Builds DualPane.exe with the MinGW-w64 cross compiler (Linux or MSYS2).
set -e
cd "$(dirname "$0")"
mkdir -p build
x86_64-w64-mingw32-windres src/dualpane.rc -O coff -o build/resources.o
x86_64-w64-mingw32-g++-posix -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-cast-function-type -municode -mwindows \
  -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 \
  src/main.cpp build/resources.o -o build/DualPane.exe \
  -static -s \
  -lole32 -loleaut32 -lshell32 -lshlwapi -luuid -lcomctl32 -lgdi32 -luxtheme -ldwmapi -ladvapi32 -lpropsys -lmsimg32 -lwinhttp -lversion -lbcrypt -lwindowscodecs -lrstrtmgr -ld2d1 -ldwrite -lruntimeobject
echo "Built build/DualPane.exe"
