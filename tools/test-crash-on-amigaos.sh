#!/bin/sh
# Power cuts under a database being written, on real Kickstart 3.1 (Copperline's disk fault injection).
# For each file system and each point of the cut: boot, run test/crash_test.c writing transactions to
# the partition, cut the disk after N writes, reset, and let the same program check the database.
#   WORK     directory where research/phase0/fs-matrix.sh built fs.toml and fs.hdf (FFS0, PFS0, SFS0,
#            all formatted); each run gets its own copy of fs.hdf
#   FS       partitions to test (default: FFS0 PFS0 SFS0)
#   CUTS     the cut points, in disk writes after boot (default: a spread of 13, up to about 80 transactions)
#   SYNC     PRAGMA synchronous for the writer (default EXTRA). With FULL the journal's deletion, which
#            commits a transaction, is not flushed, so the last commit may be rolled back: allowed then.
#   LIARS    partitions whose file system can report a flush done when the disk failed under it
#            (default: all three; see docs/durability.md): there the commit in flight at the cut may be
#            lost after SQLite reported it, and that is counted as the file system's, not a failure.
#            So this test cannot see a flush that was sent but lost. It does see one that cannot be
#            sent: that fails the commit, and a run fails if its setup did not commit, or if a cut
#            late enough for commits (WRITES_PER_COMMIT) found none. That SQLite asks for the flush is
#            checked on the host (test_dir_sync in test/vfs_test.c).
# A run passes if the database opens, passes integrity_check, its counter equals its rows, and every
# transaction the writer was told was committed is there; it counts as the file system's (not a
# failure) if FFS cannot validate its volume after the cut, or a liar lost the last commit. The machine is the one fs.toml describes (Kickstart 3.1
# from research/phase0/fs-matrix.sh).
: ${WORK:?directory with fs.toml and fs.hdf from research/phase0/fs-matrix.sh}
: ${FS:=FFS0 PFS0 SFS0} ${SYNC:=EXTRA} ${LIARS=FFS0 PFS0 SFS0}
: ${CUTS:=40 97 151 230 333 418 560 702 876 1033 1500 2222 3001}
HERE=$(cd "$(dirname "$0")/.." && pwd); cd "$HERE" || exit 1
make -f Makefile.amiga build/amiga/sqlite3.library build/amiga/crash_test build/amiga/launcher > /dev/null || exit 1
IDE='{"kind":"ide","unit":0}'
# The disk stops after N writes: every later request fails, as after a power cut. (A write cache that
# a flush empties adds nothing on this machine: the IDE path flushes after every write.)
RULES='[{"op":"write","after":{"writes":%d},"action":"cut"}]'
pass=0; fail=0; fsfail=0
for fs in $FS; do
  for n in $CUTS; do
    R=$WORK/crash/$SYNC-$fs-$n; rm -rf $R; mkdir -p $R/libs
    cp build/amiga/sqlite3.library $R/libs/ && cp build/amiga/crash_test build/amiga/launcher $R/ && cp $WORK/fs.hdf $R/fs.hdf || exit 1
    sed "s#^master = .*#master = \"$R/fs.hdf\"#" $WORK/fs.toml > $R/fs.toml
    copperline --config $R/fs.toml --noaudio --run $R/launcher --run-args "RunProg:crash_test $fs:crash.db $SYNC" --run-stack 4096 \
      --control 127.0.0.1:0 --control-info $R/ccp.json 2> $R/err.txt &
    pid=$!
    i=0; while [ ! -s $R/ccp.json ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
    if [ ! -s $R/ccp.json ]; then
      kill $pid 2>/dev/null; wait $pid 2>/dev/null
      echo "$fs cut after $n writes: copperline did not start (see $R/err.txt)"; fail=$((fail+1)); continue
    fi
    ctl() { copperline-ctl --info $R/ccp.json "$@"; }
    ctl disk.fault.set "{\"target\":$IDE,\"seed\":$n,\"id\":\"crash\",\"policy\":{\"on_clear\":\"drop\",\"rules\":$(printf "$RULES" $n)}}" > /dev/null
    # run until the cut has happened (or the writer gave up without one: a cut point past its writes)
    t=0; cut=no
    while [ $t -lt 900 ]; do
      t=$((t+5)); ctl run_until "{\"seconds\":$t}" > /dev/null
      ctl disk.fault.stats "{\"target\":$IDE}" | grep -q '"cut": *true' && { cut=yes; break; }
    done
    t=$((t+3)); ctl run_until "{\"seconds\":$t}" > /dev/null     # a little longer, then the power comes back
    ctl disk.fault.stats "{\"target\":$IDE}" > $R/stats.json 2>&1
    ctl disk.fault.clear "{\"target\":$IDE}" > /dev/null
    ctl machine.reset '{"kind":"cold"}' > /dev/null
    while [ $t -lt 1800 ] && ! grep -q '^check:' $R/check.log 2>/dev/null; do t=$((t+5)); ctl run_until "{\"seconds\":$t}" > /dev/null; done
    grep -q '^check:' $R/check.log 2>/dev/null || ctl capture.screenshot "{\"path\":\"$R/end.png\"}" > /dev/null
    ctl shutdown > /dev/null 2>&1; wait $pid 2>/dev/null
    committed=$(grep '^committed' $R/write.log 2>/dev/null | tail -1 | cut -d' ' -f2)
    line=$(grep '^check:' $R/check.log 2>/dev/null)
    # -1 for the counter and rows: the tables are not there (the setup had not committed)
    # "integrity none": no database file, which is right only if nothing was committed. At most one
    # loss is allowed, the commit in flight at the cut: with FULL (the journal's deletion is not
    # flushed) or on a liar (its flush said done). Both are that same commit, so never two.
    liar=0; case " $LIARS " in *" $fs "*) liar=1;; esac
    verdict=$(echo "$line" | awk -v c=${committed:-0} -v sync=$SYNC -v liar=$liar '{
      ic=$3; sub(";","",ic); n=$5+0; rows=$7+0; last=$9+0; c+=0;
      if (n<0 && rows<0) { n=0; rows=0; last=0 }
      if (ic=="none") { if (c==0) print "ok (no database, and nothing was committed)"; else print "MISSING"; exit }
      if (ic!="ok") print "CORRUPT"; else if (n!=rows) print "INCONSISTENT"
      else if (rows!=last) print "GAP";
      else if (last<c-1 || (last<c && sync!="FULL" && !liar)) print "LOST " c-last;
      else if (last<c && sync=="FULL") print "ok (the last commit rolled back, as FULL allows)";
      else if (last<c) print "fs: lost the commit in flight (its flush said done)";
      else print "ok" }')
    [ -n "$line" ] || verdict="NO CHECK"
    # the writer's own commits must work until the cut: a failing journal flush (os_sync_dir) fails them
    setup=$(sed -n 's/^setup \([0-9-]*\).*/\1/p' $R/write.log 2>/dev/null)
    if grep -q '^setup' $R/write.log 2>/dev/null && [ "$setup" != 0 ]; then verdict="SETUP FAILED ($setup)"
    elif [ $n -ge $((2 * ${WRITES_PER_COMMIT:-40})) ] && [ -z "$committed" ]; then verdict="NOTHING COMMITTED before the cut"
    fi
    grep -q '^volume: validating' $R/check.log 2>/dev/null && verdict="fs: volume not validated"
    err=$(grep '^error:' $R/check.log 2>/dev/null); [ -n "$err" ] && verdict="$verdict; $err"
    printf '%-5s %-5s cut after %4d writes (cut: %s): last committed %4s; %s => %s\n' $SYNC $fs $n $cut "${committed:--}" "${line#check: }" "$verdict"
    case $verdict in ok*) pass=$((pass+1));; fs:*) fsfail=$((fsfail+1));; *) fail=$((fail+1));; esac
  done
done
echo "$SYNC: $pass passed, $fsfail the file system's, $fail failed"
[ $fail -eq 0 ]
