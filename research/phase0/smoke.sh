#!/bin/sh
: ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2} ${SRC:?path to the unpacked amalgamation} ${OUT:=out}
PATH=$TOOLCHAIN/bin:$PATH; HERE=$(dirname "$0"); mkdir -p "$OUT"
OPTS="-DSQLITE_OS_OTHER=1 -DSQLITE_BYTEORDER=4321 -DNDEBUG -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_DISABLE_LFS -DSQLITE_TEMP_STORE=3"
for v in soft:-msoft-float fpu:-m68881; do n=${v%%:*}; f=${v#*:}
  m68k-amigaos-gcc -Os -m68020-60 $f $OPTS -I$SRC -noixemul -o $OUT/smoke-$n $HERE/smoke.c $SRC/sqlite3.c -lm 2>&1 | grep -v '^$' | head -20
  ls -l $OUT/smoke-$n | awk '{print $5, $9}'
done
