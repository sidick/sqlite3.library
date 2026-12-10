#!/bin/sh
# Run the boundary client against sqlite3.library on real Kickstart 3.1 in Copperline, and compare
# its transcript with the host reference (make test-abi).
#   ROM        Kickstart ROM (default: volamos's A1200 3.1, 40.68)
#   STACK      the caller's stack in bytes (default 262144; the library must also work with 4096)
#   MATHLIB    a real mathieeedoubbas.library (the client and the library still use the system's)
HERE=$(cd "$(dirname "$0")/.." && pwd); cd "$HERE" || exit 1
make -f Makefile.amiga build/amiga/sqlite3.library build/amiga/abi_client build/amiga/lib_dead build/amiga/launcher > /dev/null || exit 1
make build/host/abi_ref > /dev/null && build/host/abi_ref > build/host/abi_ref.out
: ${ROM:=$HOME/src/volamos/assets/amiga-os-310-a1200.rom} ${MATHLIB:=$HOME/amiga/wb314/full/Libs/mathieeedoubbas.library}
RUN=${RUN:-build/libtest}; rm -rf $RUN; mkdir -p $RUN/libs
cp build/amiga/sqlite3.library $MATHLIB $RUN/libs/ && cp build/amiga/abi_client build/amiga/lib_dead build/amiga/launcher $RUN/
copperline --model A1200 --fast 8M --noaudio --run $RUN/launcher --run-args "--log RunProg:lib.log RunProg:abi_client --then RunProg:lib_dead write RAM:dead.db --then RunProg:lib_dead check RAM:dead.db" \
  --run-stack ${STACK:-262144} --exit-on-return --screenshot-after 400 $RUN/end.png $ROM > /dev/null 2> $RUN/err.txt
rc=$?
# the log is the client transcript, then the dead-client test
grep -n "^write: \|^check: " $RUN/lib.log | sed 's/^[0-9]*://'
[ $rc -eq 0 ] || { echo "copperline exit $rc: the last program (lib_dead check) returns 0 when all is well"; exit 1; }
grep -q "^write: transaction open (rc 0)" $RUN/lib.log || { echo "dead-client test: the writer did not get its transaction open"; exit 1; }
grep -q "^check: ok" $RUN/lib.log || { echo "dead-client test FAILED"; exit 1; }
sed -n '1,/^done$/p' $RUN/lib.log > $RUN/client.log
diff build/host/abi_ref.out $RUN/client.log > $RUN/diff.txt
if [ ! -s $RUN/diff.txt ]; then echo "real Kickstart: transcript identical to the host reference"
# The system's mathieeedoubbas.library has no infinity: it saturates, and what SQLite makes of that differs.
# Our own soft-float (Phase 2) removes this.
elif cmp -s $RUN/diff.txt test/abi_known_diff.txt; then echo "real Kickstart: identical except the known difference (the system math library has no infinity)"
else echo "DIFFERS (see $RUN/diff.txt):"; head -10 $RUN/diff.txt; exit 1; fi
