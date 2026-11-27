#!/bin/sh
# Builds the static libraries ScummVM_SAGA_080 links: Tremor (Ogg Vorbis
# integer decoder), zlib and libpng, for 68040 + FPU, into ./prefix.
# libogg comes from the cross toolchain (m68k-amigaos/lib/libogg.a).
# Toolchain used for the release: ApolloCrossDev GCC 6.5 (m68k-amigaos-gcc).
set -e
P=$(pwd)/prefix
CFLAGS="-m68040 -m68881 -O2 -fomit-frame-pointer -noixemul"
mkdir -p src build/tremor build/zlib build/libpng $P/lib $P/include/tremor

[ -d src/tremor ] || git clone https://gitlab.xiph.org/xiph/tremor.git src/tremor
(cd src/tremor && git checkout -q 820fb32)
[ -d src/zlib ] || git clone -q --depth 1 --branch v1.3.2 https://github.com/madler/zlib.git src/zlib
[ -d src/libpng ] || git clone -q --depth 1 --branch v1.6.59 https://github.com/pnggroup/libpng.git src/libpng

cd build/tremor
for f in mdct block window synthesis info floor1 floor0 vorbisfile res012 \
         mapping0 registry codebook sharedbook; do
	m68k-amigaos-gcc $CFLAGS -I../../src/tremor -c ../../src/tremor/$f.c -o $f.o
done
rm -f $P/lib/libvorbisidec.a
m68k-amigaos-ar rcs $P/lib/libvorbisidec.a *.o
cp ../../src/tremor/ivorbiscodec.h ../../src/tremor/ivorbisfile.h \
   ../../src/tremor/config_types.h $P/include/tremor/

cd ../zlib
for f in adler32 crc32 deflate infback inffast inflate inftrees trees zutil \
         compress uncompr gzclose gzlib gzread gzwrite; do
	m68k-amigaos-gcc $CFLAGS -I../../src/zlib -c ../../src/zlib/$f.c -o $f.o
done
rm -f $P/lib/libz.a
m68k-amigaos-ar rcs $P/lib/libz.a *.o
cp ../../src/zlib/zlib.h ../../src/zlib/zconf.h $P/include/

cd ../libpng
cp ../../src/libpng/scripts/pnglibconf.h.prebuilt pnglibconf.h
for f in png pngerror pngget pngmem pngpread pngread pngrio pngrtran pngrutil \
         pngset pngtrans pngwio pngwrite pngwtran pngwutil; do
	m68k-amigaos-gcc $CFLAGS -DPNG_ARM_NEON_OPT=0 -I. -I../../src/libpng -I$P/include \
		-c ../../src/libpng/$f.c -o $f.o
done
rm -f $P/lib/libpng16.a
m68k-amigaos-ar rcs $P/lib/libpng16.a *.o
cp ../../src/libpng/png.h ../../src/libpng/pngconf.h pnglibconf.h $P/include/
echo "done: $P"
