#!/bin/sh
# Run the boundary client against sqlite3.library on real Kickstart 3.1 in Copperline, and compare
# its transcript with the host reference (make test-abi).
#   ROM        Kickstart ROM (default: volamos's A1200 3.1, 40.68)
#   NO_VBCC    skip the vbcc client run (it needs the system math libraries)
#   STACK      the caller's stack in bytes (default 262144; the library must also work with 4096)
#   MATHLIB    mathieeedoubbas.library for the vbcc client and the shell (their own arithmetic and strtod use it)
#   MULTI_DB, MULTI_N, MULTI_K   the multi-program test's database (RAM:multi.db), workers (4), transactions each (25)
HERE=$(cd "$(dirname "$0")/.." && pwd); cd "$HERE" || exit 1
make -f Makefile.amiga build/amiga/sqlite3.library build/amiga/abi_client build/amiga/lib_dead build/amiga/link_client build/amiga/lib_multi build/amiga/stack_setting build/amiga/sqlite3 build/amiga/launcher $([ -n "$NO_VBCC" ] || echo build/amiga/abi_client_vbcc) > /dev/null || exit 1
make build/host/abi_ref > /dev/null && build/host/abi_ref > build/host/abi_ref.out
: ${ROM:=$HOME/src/volamos/assets/amiga-os-310-a1200.rom}
RUN=${RUN:-build/libtest}; rm -rf $RUN; mkdir -p $RUN/libs
# no mathieeedoubbas.library is provided: nothing may need it
cp build/amiga/sqlite3.library $RUN/libs/ && cp build/amiga/abi_client build/amiga/lib_dead build/amiga/link_client build/amiga/lib_multi build/amiga/launcher $RUN/
copperline --model A1200 --fast 8M --noaudio --run $RUN/launcher --run-args "--log RunProg:lib.log RunProg:abi_client --then RunProg:lib_dead write RAM:dead.db --then RunProg:lib_dead check RAM:dead.db --then RunProg:link_client" \
  --run-stack ${STACK:-262144} --exit-on-return --screenshot-after 400 $RUN/end.png $ROM > /dev/null 2> $RUN/err.txt
rc=$?
# the log is the client transcript, then the dead-client test
grep -n "^write: \|^check: " $RUN/lib.log | sed 's/^[0-9]*://'
if [ $rc -ne 0 ]; then
  echo "copperline exit $rc (expected 0; a program in the chain failed or the run timed out; screen in $RUN/end.png)"
  sed -n '1,/^done$/p' $RUN/lib.log | diff build/host/abi_ref.out - | head -10; tail -5 $RUN/lib.log; exit 1
fi
grep -qx "step 101: text-42 81985529216486895 5" $RUN/lib.log && echo "link library: auto-open and a bare sqlite3_free as a destructor work" || { echo "link_client gave the wrong answer"; exit 1; }
grep -q "^write: transaction open (rc 0)" $RUN/lib.log || { echo "dead-client test: the writer did not get its transaction open"; exit 1; }
grep -q "^check: ok" $RUN/lib.log || { echo "dead-client test FAILED"; exit 1; }
sed -n '1,/^done$/p' $RUN/lib.log > $RUN/client.log
diff build/host/abi_ref.out $RUN/client.log > $RUN/diff.txt && echo "real Kickstart: transcript identical to the host reference" || { echo "DIFFERS (see $RUN/diff.txt):"; head -10 $RUN/diff.txt; exit 1; }

# The same client built with vbcc, a second compiler: 64-bit values, doubles and callbacks cross as the SFD says.
# vbcc's own double arithmetic calls the system math libraries (-lmieee opens both), so this run, unlike the one above, has them.
: ${MATHLIB:=$HOME/amiga/wb314/full/Libs/mathieeedoubbas.library}
if [ -n "$NO_VBCC" ]; then
  echo "vbcc client not run on Kickstart (NO_VBCC set)"
elif [ -f $MATHLIB ] && [ -f $(dirname $MATHLIB)/mathieeedoubtrans.library ]; then
  V=$RUN/vbcc; rm -rf $V; mkdir -p $V/libs
  cp build/amiga/sqlite3.library $MATHLIB $(dirname $MATHLIB)/mathieeedoubtrans.library $V/libs/ && cp build/amiga/abi_client_vbcc build/amiga/launcher $V/
  copperline --model A1200 --fast 8M --noaudio --run $V/launcher --run-args "--log RunProg:vbcc.log RunProg:abi_client_vbcc" \
    --run-stack ${STACK:-262144} --exit-on-return --screenshot-after 400 $V/end.png $ROM > /dev/null 2> $V/err.txt
  diff build/host/abi_ref.out $V/vbcc.log > $V/diff.txt && echo "real Kickstart, vbcc client: transcript identical to the host reference" \
    || { echo "vbcc client DIFFERS (see $V/diff.txt):"; head -10 $V/diff.txt; exit 1; }
else
  echo "vbcc client: no $MATHLIB to give it (and mathieeedoubtrans.library beside it); set MATHLIB, or NO_VBCC=1 to skip"; exit 1
fi

# Several programs at once through the one library, one of them dying in the middle of a write.
M=$RUN/multi; rm -rf $M; mkdir -p $M/libs; cp build/amiga/sqlite3.library $M/libs/ && cp build/amiga/lib_multi build/amiga/launcher $M/
copperline --model A1200 --fast 8M --noaudio --run $M/launcher --run-args "--log RunProg:multi.log RunProg:lib_multi run ${MULTI_DB:-RAM:multi.db} ${MULTI_N:-4} ${MULTI_K:-25} crash" \
  --run-stack 4096 --exit-on-return --screenshot-after 1500 $M/end.png $ROM > /dev/null 2> $M/err.txt
rc=$?
cat $M/multi.log 2>/dev/null
[ $rc -eq 0 ] && grep -qx "multi: ok" $M/multi.log || { echo "multi-program test FAILED (copperline exit $rc; screen in $M/end.png)"; exit 1; }

# The library stack's size from ENV:sqlite3/stack, set before the library is first opened.
S=$RUN/stackset; rm -rf $S; mkdir -p $S/libs; cp build/amiga/sqlite3.library $S/libs/ && cp build/amiga/stack_setting build/amiga/launcher $S/
copperline --model A1200 --fast 8M --noaudio --run $S/launcher --run-args "--log RunProg:stack.log RunProg:stack_setting set 512K --then RunProg:stack_setting 480 512" \
  --run-stack 4096 --exit-on-return --screenshot-after 300 $S/end.png $ROM > /dev/null 2> $S/err.txt
rc=$?
cat $S/stack.log 2>/dev/null
[ $rc -eq 0 ] && grep -q ": ok$" $S/stack.log || { echo "stack setting test FAILED (copperline exit $rc; screen in $S/end.png)"; exit 1; }

# The shell, using the library: test/shell_test.sql must print what the host shell prints (make test-shell-volamos
# makes the reference). The shell's strtod and atof are libnix's, which use the system math library, and libnix
# opens locale.library for it; both are in any installed system's LIBS:, but not on the minimal boot volume.
if [ -f "$MATHLIB" ] && [ -f $(dirname $MATHLIB)/locale.library ]; then
  make build/host/sqlite3-ours > /dev/null && (cd test && ../build/host/sqlite3-ours -batch :memory: ".read shell_test.sql" > ../build/host/shell_ref.out 2> ../build/host/shell_ref.err)
  H=$RUN/shell; rm -rf $H; mkdir -p $H/libs; cp build/amiga/sqlite3.library $MATHLIB $(dirname $MATHLIB)/locale.library $H/libs/ && cp build/amiga/sqlite3 build/amiga/launcher test/shell_test.sql $H/
  copperline --model A1200 --fast 8M --noaudio --run $H/launcher --run-args "--log RunProg:shell.log RunProg:sqlite3 -batch :memory: \".read RunProg:shell_test.sql\"" \
    --run-stack 4096 --exit-on-return --screenshot-after 300 $H/end.png $ROM > /dev/null 2> $H/err.txt
  # Only the output is compared here: libnix sends stderr to the console, which the launcher's log does not
  # catch on 3.1. The error lines are compared under volamos (make test-shell-volamos).
  diff -a build/host/shell_ref.out $H/shell.log > $H/diff.txt \
    && echo "real Kickstart: the shell over the library prints what the host shell does" \
    || { echo "shell DIFFERS (see $H/diff.txt; screen in $H/end.png):"; head -10 $H/diff.txt; exit 1; }
else
  echo "shell not run on Kickstart: no $MATHLIB (and locale.library beside it)"
fi
