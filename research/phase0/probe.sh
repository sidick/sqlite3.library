#!/bin/sh
# Build the stack probe (soft float, default and trimmed limits) against the stub VFS.
: ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2} ${SRC:?path to the unpacked amalgamation} ${OUT:=out}
PATH=$TOOLCHAIN/bin:$PATH; HERE=$(dirname "$0"); mkdir -p "$OUT"
OPTS="-DSQLITE_OS_OTHER=1 -DSQLITE_BYTEORDER=4321 -DNDEBUG -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_DISABLE_LFS -DSQLITE_TEMP_STORE=3"
CC="m68k-amigaos-gcc -m68020-60 -msoft-float -noixemul -I$SRC"
[ -f $OUT/sqlite3-Os.o ] || $CC -Os $OPTS -c -o $OUT/sqlite3-Os.o $SRC/sqlite3.c
[ -f $OUT/sqlite3-O2.o ] || $CC -O2 $OPTS -c -o $OUT/sqlite3-O2.o $SRC/sqlite3.c
for o in Os O2; do $CC -Os -o $OUT/stackprobe-$o $HERE/stackprobe.c $HERE/stubvfs.c $OUT/sqlite3-$o.o -lm; done
ls -l $OUT/stackprobe-*
