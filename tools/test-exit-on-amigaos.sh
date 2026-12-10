#!/bin/sh
# What happens to a database when a program ends in the middle of a transaction, on real AmigaOS
# (Copperline, Kickstart 3.1). Two sessions on the FFS partition from research/phase0/fs-matrix.sh:
#   release  the program releases its files at exit (amivfs_close_all): the next program opens the
#            database, finds the interrupted transaction rolled back, and is not locked out
#   leak     the program does not: AmigaOS leaves the file held, and the next program gets "busy"
# The point of the second is to show that without the exit handler nothing else would clean up.
: ${WORK:?directory where research/phase0/fs-matrix.sh built fs.toml and fs.hdf}
HERE=$(cd "$(dirname "$0")/.." && pwd)
cd "$HERE" && make -f Makefile.amiga build/amiga/exit_test build/amiga/launcher > /dev/null || exit 1
: ${MATHLIB:=$HOME/amiga/wb314/full/Libs/mathieeedoubbas.library}
RUN=$WORK/exitrun; rm -rf $RUN; mkdir -p $RUN/libs; cp $MATHLIB $RUN/libs/
cp build/amiga/exit_test build/amiga/launcher $RUN/
for variant in release leak; do
  xdftool $WORK/fs.hdf open part=FFS0 + format FFS0 ffs+intl > /dev/null     # a clean FFS partition each time
  extra=; [ $variant = leak ] && extra=" leak"
  copperline --config $WORK/fs.toml --noaudio --run $RUN/launcher --run-stack 262144 \
    --run-args "--log RunProg:$variant.log RunProg:exit_test FFS0: crash$extra --then RunProg:exit_test FFS0: check" \
    --exit-on-return --screenshot-after 300 $WORK/end-exit.png > /dev/null 2>&1
  echo "== $variant (exit $?)"; cat $RUN/$variant.log 2>&1
done
