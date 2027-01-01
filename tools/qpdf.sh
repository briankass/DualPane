#!/bin/sh
# Gets the source code of qpdf and zlib and builds the library DualPane changes
# PDFs with, build/qpdf/libqpdf.a. Does nothing if it's there already.
#
# qpdf is by Jay Berkenbilt and Manfred Holger, https://qpdf.org. License:
# Apache 2.0. zlib is by Jean-loup Gailly and Mark Adler, https://zlib.net.
set -e
cd "$(dirname "$0")/.."
tools="$PWD/tools/qpdf"

# What the tags have to point to, so that it's this source code and no other.
qpdf_version=v12.4.4
qpdf_commit=007cd91a12f33407b403da68f8610afaf9eefca5
zlib_version=v1.3.2
zlib_commit=da607da739fa6047df13e66a2af6b8bec7c2a498

mkdir -p build/qpdf
cd build/qpdf
stamp="$qpdf_commit $zlib_commit $(cat "$tools"/* "$tools.sh" | sha256sum | cut -c1-16)"
if [ "$(cat built 2>/dev/null)" = "$stamp" ] && [ -f libqpdf.a ]; then
  exit 0
fi

get() {  # folder, address, tag, commit
  if [ "$(git -C "$1" rev-parse HEAD 2>/dev/null)" != "$4" ]; then
    rm -rf "$1"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$3" "$2" "$1"
  fi
  if [ "$(git -C "$1" rev-parse HEAD)" != "$4" ]; then
    echo "The source code of $1 $3 isn't the expected one." >&2
    exit 1
  fi
}
get source https://github.com/qpdf/qpdf "$qpdf_version" "$qpdf_commit"
get zlib https://github.com/madler/zlib "$zlib_version" "$zlib_commit"

rm -rf libqpdf.a objects config
mkdir -p objects config/qpdf
cat > config/qpdf/qpdf-config.h <<'CONFIG'
#define DEFAULT_CRYPTO "native"
#define USE_CRYPTO_NATIVE 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_EXTERN_LONG_TIMEZONE 1
#define HAVE_FSEEKO64 1
#define SIZEOF_SIZE_T 8
CONFIG

# For -fno-ipa-ra, see 7zip.sh.
# Everything but the JPEG part and what OpenSSL and GnuTLS are for.
ls source/libqpdf/*.cc source/libqpdf/*.c zlib/*.c "$tools/no_jpeg.cc" |
  grep -v -e /Pl_DCT.cc -e _openssl.cc -e _gnutls.cc -e /qpdf-c.cc \
    -e /qpdfjob-c.cc -e /qpdflogger-c.cc -e /gz > files
xargs -P "$(nproc)" -I{} sh -c '
  file="{}"
  object="objects/$(basename "$file").o"
  common="-O2 -fno-ipa-ra -w -ffunction-sections -fdata-sections -DQPDF_DISABLE_QTC=1 \
    -Iconfig -Isource/include -Isource/libqpdf -Izlib"
  case "$file" in
    *.c) x86_64-w64-mingw32-gcc-posix $common -c "$file" -o "$object" ;;
    *) x86_64-w64-mingw32-g++-posix -std=c++20 $common -I"$0" \
      -c "$file" -o "$object" ;;
  esac' "$tools" < files
x86_64-w64-mingw32-ar crs libqpdf.a objects/*.o

{
  echo "DualPane changes PDFs with qpdf ${qpdf_version#v} (https://qpdf.org) and"
  echo "zlib ${zlib_version#v} (https://zlib.net)."
  echo
  cat source/NOTICE.md
  echo
  cat source/LICENSE.txt
  echo
  cat zlib/LICENSE
} > qpdf-LICENSE.txt
echo "$stamp" > built
echo "Built build/qpdf/libqpdf.a"
