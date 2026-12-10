#!/bin/sh
# Run the in-guest test suite on real file systems under real Kickstart 3.1 in Copperline.
# Uses the disk images and config that research/phase0/fs-matrix.sh builds in $WORK (run that first).
#   WORK  the directory fs-matrix.sh used
: ${WORK:?directory where research/phase0/fs-matrix.sh built fs.toml, fs.hdf and ffs.adf}
HERE=$(cd "$(dirname "$0")/.." && pwd)
cd "$HERE" && make -f Makefile.amiga build/amiga/amiga_test build/amiga/launcher > /dev/null || exit 1
: ${MATHLIB:=$HOME/amiga/wb314/full/Libs/mathieeedoubbas.library}   # a real one; see test/launcher.c
RUN=$WORK/testrun; mkdir -p $RUN; rm -f $RUN/*.log
mkdir -p $RUN/libs && cp $MATHLIB $RUN/libs/ && cp build/amiga/amiga_test build/amiga/launcher $RUN/ && cp build/fixture/hotfix.* $RUN/ 2>/dev/null
fail=0
for vol in ${VOLS:-RAM: DF1: FFS0: PFS0: SFS0:}; do
  n=$(echo $vol | tr -d ':' | tr A-Z a-z)
  # FFS answers ACTION_FLUSH without flushing, so a session that ends right after writing can leave the
  # volume needing validation, and the next session then meets a "not validated" requester or write errors.
  # Start each FFS volume from a freshly formatted image instead of depending on how the last one ended.
  case $vol in
    DF1:)  rm -f $WORK/ffs.adf; xdftool $WORK/ffs.adf create + format FLOPPYFFS ffs > /dev/null ;;
    FFS0:) xdftool $WORK/fs.hdf open part=FFS0 + format FFS0 ffs+intl > /dev/null ;;
  esac
  copperline --config $WORK/fs.toml --noaudio --run $RUN/launcher --run-args "RunProg:amiga_test $vol RunProg: RunProg:$n.log" \
    --run-stack 262144 --exit-on-return --screenshot-after 1500 $WORK/end-test-$n.png > /dev/null 2> $RUN/$n.err
  rc=$?
  printf '== %-6s exit %s: %s\n' $vol $rc "$(tail -1 $RUN/$n.log 2>/dev/null)"
  [ $rc -eq 0 ] || fail=1
done
exit $fail
