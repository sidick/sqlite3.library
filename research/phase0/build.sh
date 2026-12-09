#!/bin/sh
# Phase 0 size probe: compile the unmodified amalgamation to an object file under several option sets.
: ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2} ${SRC:?path to the unpacked amalgamation} ${OUT:=out}
PATH=$TOOLCHAIN/bin:$PATH; HERE=$(dirname "$0"); mkdir -p "$OUT"
BASE="-DSQLITE_OS_OTHER=1 -DSQLITE_BYTEORDER=4321 -DNDEBUG"
MIN="$BASE -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_PROGRESS_CALLBACK -DSQLITE_DQS=0 -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_MAX_EXPR_DEPTH=0 -DSQLITE_OMIT_DECLTYPE -DSQLITE_OMIT_AUTOINIT -DSQLITE_LIKE_DOESNT_MATCH_BLOBS -DSQLITE_USE_ALLOCA -DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_DISABLE_LFS"
run() { name=$1; shift
  if m68k-amigaos-gcc -c "$@" -o $OUT/$name.o $SRC/sqlite3.c 2>$OUT/$name.log; then
    printf '%-28s ' $name; m68k-amigaos-size $OUT/$name.o | tail -1
  else printf '%-28s FAILED (%s errors)\n' $name "$(grep -c 'error' $OUT/$name.log)"; fi
  printf '   warnings: %s\n' "$(grep -c 'warning:' $OUT/$name.log)"; }
run default-Os      -Os -m68020-60 -msoft-float $BASE -DSQLITE_THREADSAFE=1 -DSQLITE_MUTEX_APPDEF=1
run default-O2      -O2 -m68020-60 -msoft-float $BASE -DSQLITE_THREADSAFE=1 -DSQLITE_MUTEX_APPDEF=1
run recommended-Os  -Os -m68020-60 -msoft-float $MIN
run nojson-Os       -Os -m68020-60 -msoft-float $MIN -DSQLITE_OMIT_JSON
run fts5-Os         -Os -m68020-60 -msoft-float $MIN -DSQLITE_ENABLE_FTS5
run rtree-Os        -Os -m68020-60 -msoft-float $MIN -DSQLITE_ENABLE_RTREE
run math-Os         -Os -m68020-60 -msoft-float $MIN -DSQLITE_ENABLE_MATH_FUNCTIONS
run fpu-Os          -Os -m68020-60 -m68881 $MIN
run m68000-Os       -Os -m68000 -msoft-float $MIN
run int32-Os        -Os -m68020-60 -msoft-float $MIN -DSQLITE_INT64_TYPE=long -DSQLITE_32BIT_ROWID
echo; echo "undefined symbols (recommended-Os):"; m68k-amigaos-nm -u $OUT/recommended-Os.o | awk '{print $2}' | tr '\n' ' '
echo; echo "undefined symbols (default-Os):"; m68k-amigaos-nm -u $OUT/default-Os.o | awk '{print $2}' | tr '\n' ' '
echo; echo "undefined symbols (fpu-Os):"; m68k-amigaos-nm -u $OUT/fpu-Os.o | awk '{print $2}' | tr '\n' ' '; echo
