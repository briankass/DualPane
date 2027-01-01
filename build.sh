#!/bin/sh
# Builds DualPane.exe with the MinGW-w64 cross compiler (Linux or MSYS2). The
# first time, this also gets the source code of 7-Zip and qpdf and builds that.
set -e
cd "$(dirname "$0")"
mkdir -p build
sh tools/7zip.sh
sh tools/qpdf.sh
# For -fno-ipa-ra, see tools/7zip.sh.
flags="-std=c++20 -O2 -fno-ipa-ra -Wall -municode \
  -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006"
x86_64-w64-mingw32-windres src/dualpane.rc -O coff -o build/resources.o
x86_64-w64-mingw32-g++-posix $flags -Ibuild/7zip/source/CPP \
  -c src/archive_engine.cpp -o build/archive_engine.o
x86_64-w64-mingw32-g++-posix -std=c++20 -O2 -fno-ipa-ra -Wall -DQPDF_DISABLE_QTC=1 \
  -Ibuild/qpdf/source/include -Itools/qpdf \
  -c src/pdf_engine.cpp -o build/pdf_engine.o
# 7-Zip's formats add themselves to a list when the program starts, so all of
# the library has to be in it.
x86_64-w64-mingw32-g++-posix $flags -Wextra -Wno-missing-field-initializers -Wno-cast-function-type -mwindows \
  src/main.cpp build/archive_engine.o build/pdf_engine.o \
  build/resources.o build/qpdf/libqpdf.a \
  -Wl,--whole-archive build/7zip/lib7zip.a -Wl,--no-whole-archive \
  -o build/DualPane.exe \
  -static -s \
  -lole32 -loleaut32 -lshell32 -lshlwapi -luuid -lcomctl32 -lgdi32 -luxtheme -ldwmapi -ladvapi32 -lpropsys -lmsimg32 -lwinhttp -lversion -lbcrypt -lwindowscodecs -lrstrtmgr -ld2d1 -ldwrite -lruntimeobject -lshcore
echo "Built build/DualPane.exe"
