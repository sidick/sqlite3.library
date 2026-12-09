#!/bin/sh
# Build speedtest1 in four variants (soft float / FPU code, -Os / -O2) against the stub VFS.
: ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2} ${SRC:?path to the unpacked amalgamation} ${SPEEDTEST:?path to speedtest1.c} ${OUT:=out}
PATH=$TOOLCHAIN/bin:$PATH; HERE=$(dirname "$0"); mkdir -p "$OUT"
OPTS="-DSQLITE_OS_OTHER=1 -DSQLITE_BYTEORDER=4321 -DNDEBUG -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_DISABLE_LFS -DSQLITE_TEMP_STORE=3"
for f in soft:-msoft-float fpu:-m68881; do for o in Os O2; do n=${f%%:*}-$o
  CC="m68k-amigaos-gcc -m68020-60 ${f#*:} -noixemul -I$SRC"
  [ -f $OUT/sqlite3-$n.o ] || $CC -$o $OPTS -c -o $OUT/sqlite3-$n.o $SRC/sqlite3.c
  $CC -Os -o $OUT/speedtest1-$n $SPEEDTEST $HERE/stubvfs.c $OUT/sqlite3-$n.o -lm 2>&1 | grep -E 'error|undefined' | head
  ls -l $OUT/speedtest1-$n | awk '{print $5, $9}'
done; done
