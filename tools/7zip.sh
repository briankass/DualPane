#!/bin/sh
# Gets the source code of 7-Zip and builds the library DualPane opens archives
# with, build/7zip/lib7zip.a. Does nothing if it's there already.
#
# 7-Zip is by Igor Pavlov, www.7-zip.org. License: GNU LGPL, with a restriction
# for the RAR code (it may not be used to make a program that creates RAR
# archives), see DOC/License.txt in the source code.
set -e
cd "$(dirname "$0")/.."

version=26.06
# What the tag has to point to, so that it's this source code and no other.
commit=d3296e39e1f1f92c7b41c0c3848e65640428d42d

# GCC 13 for Windows can think that a function from a header leaves some
# registers alone when the linker then takes another file's version of it, which
# doesn't. That made a loop never end, so everything is built with this.
safe="-fno-ipa-ra"
stamp="$commit $safe"

mkdir -p build/7zip
cd build/7zip
if [ "$(cat built 2>/dev/null)" = "$stamp" ] && [ -f lib7zip.a ]; then
  exit 0
fi
if [ "$(git -C source rev-parse HEAD 2>/dev/null)" != "$commit" ]; then
  rm -rf source
  git -c advice.detachedHead=false clone -q --depth 1 --branch "$version" \
    https://github.com/ip7z/7zip source
fi
if [ "$(git -C source rev-parse HEAD)" != "$commit" ]; then
  echo "The source code of 7-Zip $version isn't the expected one." >&2
  exit 1
fi

library="$PWD/lib7zip.a"
objects="$PWD/objects"
makefile="$PWD/../../tools/7zip.mak"
rm -rf "$library" "$objects"
mkdir -p "$objects"
make -s -j"$(nproc)" -C source/CPP/7zip/Bundles/Format7zF -f "$makefile" \
  CROSS_COMPILE=x86_64-w64-mingw32- \
  CC="x86_64-w64-mingw32-gcc-posix $safe" \
  CXX="x86_64-w64-mingw32-g++-posix $safe" \
  IS_MINGW=1 MSYSTEM=1 O="$objects" LIBRARY="$library" library
cp source/DOC/License.txt 7-Zip-LICENSE.txt
echo "$stamp" > built
echo "Built build/7zip/lib7zip.a"
