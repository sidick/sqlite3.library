#!/bin/sh
# Power cuts under a database being written, on real Kickstart 3.1 (Copperline's disk fault injection).
# For each file system: first a control run, then one run per cut point. Each boots, runs
# test/crash_test.c writing transactions to the partition, and:
#   control  runs to 20 seconds after power-on with no fault. The writer must set up, commit at least
#            5 transactions and fail none. This is where the library's own commit path is judged:
#            under EXTRA, a journal directory that cannot be locked, or a flush the file system
#            refuses where its reply is believed (docs/locking.md, Sync), fails every commit. At
#            FULL there is no flush of the journal's deletion to judge (the files' own flushes still
#            are), and the line says so.
#   cut N    cuts the disk after N writes, resets, and lets the same program check the database. It
#            passes if the database opens, passes integrity_check, its counter equals its rows, and
#            every transaction the writer was told was committed is there, less at most the last one
#            at FULL (any number on a liar, below). Failed commits are not judged here: after a cut,
#            an honest file system makes them fail.
# Settings:
#   WORK     directory where research/phase0/fs-matrix.sh built fs-base.toml and fs.hdf (FFS0, PFS0,
#            SFS0, all formatted; the machine is the one fs-base.toml describes, with the disk added
#            for TARGET); each run gets its own copy. Its path, absolute, may hold no space, quote,
#            backslash, '#', '&' or other character the TOML and shell lines here would need escaped
#   FS       partitions to test (default: FFS0 PFS0 SFS0)
#   CUTS     the cut points, in disk writes after boot (default: a spread of 13, up to about 80
#            transactions; empty for the control runs alone)
#   LIMIT    seconds of the host's time each half of a run (writer, checker) may take, to within
#            30 seconds (default 3600; one takes seconds to
#            minutes here); a run out of time fails, so raise it on a slow host
#   SYNC     PRAGMA synchronous for the writer: EXTRA (the default) or FULL, as a name in any case
#            or as 3 or 2; anything else is refused before the build (OFF and NORMAL allow losses
#            this test does not model). The verdicts go by the level the writer reports, and a run
#            whose writer reports another level fails. At FULL the journal's deletion, which
#            commits a transaction, is not flushed, so the last commit may be rolled back.
#   TARGET   copperhf (default): the disk on Copperline's copperhf.device, which reports failed
#            writes; any lost commit fails the run, so this is where the library's flushing is judged.
#            Or ide: the A1200's IDE, through the ROM's scsi.device, which does not report them
#            (docs/durability.md); that shows what the ROM's driver loses, judging consistency only.
#   LIARS    partitions whose file system can report a flush done when the disk failed under it
#            (default: all three on ide; none on copperhf, where setting it is refused): any number of
#            lost commits, or the database file itself, is then the file system's (in truth the ROM
#            driver's), not a failure, as long as what is there is consistent.
# Results counted as the file system's, not failures: those losses on a liar, and an FFS volume its
# validator cannot repair after the cut (the verdict underneath is shown with it), when the checker
# finished (it turns off requesters, so a volume it cannot write to fails rather than blocks). A
# run that does not finish fails: the guest halted (its clock no longer moves), the emulator exited,
# or the run used up LIMIT (the emulator is then stopped). If the writer's guest halts after the
# cut, the machine is still reset and checked, for the database's result.
# The cut runs cannot see a flush that was sent but lost; that SQLite asks for it is checked on the host
# (test_dir_sync in test/vfs_test.c); the control run catches a journal flush that cannot be sent or
# is refused, not one that is skipped.
: ${WORK:?directory with fs-base.toml and fs.hdf from research/phase0/fs-matrix.sh}
WORK=$(CDPATH= cd -- "$WORK" > /dev/null && pwd -P) || exit 1   # absolute: the script changes directory
case $WORK in *[!A-Za-z0-9/._+,:@=-]*) echo "WORK=$WORK: letters, digits and / . _ + , : @ = - only"; exit 1;; esac
[ -f "$WORK/fs-base.toml" ] && [ -f "$WORK/fs.hdf" ] || { echo "$WORK: no fs-base.toml or fs.hdf (run research/phase0/fs-matrix.sh)"; exit 1; }
grep -q '^\[floppy\.df1\]' "$WORK/fs-base.toml" || ! grep -q '^rom = "/' "$WORK/fs-base.toml" &&
  { echo "$WORK/fs-base.toml: from an older fs-matrix.sh (a shared floppy, or a relative ROM): run it again"; exit 1; }
: ${FS:=FFS0 PFS0 SFS0} ${SYNC:=EXTRA} ${TARGET:=copperhf}
case $FS in *[!A-Za-z0-9[:space:]]*) echo "FS=$FS: partition names, letters and digits only"; exit 1;; esac
case $FS in *[![:space:]]*) ;; *) echo "FS: no partition named"; exit 1;; esac
TARGET=$(echo "$TARGET" | tr A-Z a-z)
case $TARGET in
  ide)      : ${LIARS=FFS0 PFS0 SFS0};;
  copperhf) case $LIARS in *[![:space:]]*) echo "LIARS=$LIARS: not on copperhf, where any lost commit fails"; exit 1;; esac;;
  *)        echo "TARGET=$TARGET: ide or copperhf"; exit 1;;
esac
: ${LIMIT:=3600}
: ${CUTS=40 97 151 230 333 418 560 702 876 1033 1500 2222 3001}
case $CUTS in *[!0-9[:space:]]*) echo "CUTS=$CUTS: numbers of writes only"; exit 1;; esac
for n in $CUTS; do case $n in 0*) echo "CUTS=$CUTS: from 1, without leading zeros"; exit 1;; esac; done
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." > /dev/null && pwd -P); cd "$HERE" || exit 1
case $LIMIT in ''|0*|*[!0-9]*|????????*) echo "LIMIT=$LIMIT: a whole number of seconds, 1 to 9999999"; exit 1;; esac
case $(echo "$SYNC" | tr a-z A-Z) in FULL|2) SYNC=FULL;; EXTRA|3) SYNC=EXTRA;; *) echo "SYNC=$SYNC: FULL or EXTRA only"; exit 1;; esac
make -f Makefile.amiga build/amiga/sqlite3.library build/amiga/crash_test build/amiga/launcher > /dev/null || exit 1
DISK="{\"kind\":\"$TARGET\",\"unit\":0}"
pass=0; fail=0; fsfail=0
count(){ case $1 in ok*) pass=$((pass+1));; fs:*) fsfail=$((fsfail+1));; *) fail=$((fail+1));; esac; }

# boot NAME FS: a fresh disk and a paused machine running the writer, with ctl() talking to it
boot(){
  R=$WORK/crash/$TARGET-$SYNC-$2-$1; rm -rf $R; mkdir -p $R/libs
  cp build/amiga/sqlite3.library $R/libs/ && cp build/amiga/crash_test build/amiga/launcher $R/ && cp $WORK/fs.hdf $R/fs.hdf || exit 1
  case $TARGET in                                      # the machine, and the disk on TARGET
    copperhf) table=copperhf; key=unit0;;
    *)        table=ide; key=master;;
  esac
  { cat $WORK/fs-base.toml; printf '[%s]\n%s = "%s"\n' $table $key "$R/fs.hdf"; } > $R/fs.toml
  copperline --config $R/fs.toml --noaudio --run $R/launcher --run-args "RunProg:crash_test $2:crash.db $SYNC" --run-stack 4096 \
    --control 127.0.0.1:0 --control-info $R/ccp.json 2>> $R/err.txt &
  pid=$!; DEADLINE=$(( $(date +%s) + LIMIT ))
  i=0; while [ ! -s $R/ccp.json ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
  [ -s $R/ccp.json ] && return 0
  kill9; return 1
}
# ctl: a call to the emulator, cut off at the run's DEADLINE (with 30 seconds' grace, for the
# calls that clean up after it)
ctl(){
  grace=$(( DEADLINE - $(date +%s) )); [ $grace -lt 30 ] && grace=30
  perl -e 'alarm shift; exec @ARGV' $grace copperline-ctl --info $R/ccp.json "$@"
}
# kill9: the emulator gone, at once; pid is forgotten once reaped, so it is never signalled again
kill9(){ [ -n "$pid" ] && { kill -9 $pid 2>/dev/null; wait $pid 2>/dev/null; }; pid=; }
# stop: shut the emulator down, killing it if it has not gone in 10 seconds
stop(){
  [ -n "$pid" ] || return
  perl -e 'alarm shift; exec @ARGV' 10 copperline-ctl --info $R/ccp.json shutdown > /dev/null 2>&1
  i=0; while kill -0 $pid 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
  kill9
}
# shot [NAME]: a screenshot (NAME.png, default end.png) of the machine, if the emulator is running
shot(){ kill -0 $pid 2>/dev/null && ctl capture.screenshot "{\"path\":\"$R/${1:-end}.png\"}" > /dev/null 2>> $R/err.txt; }
# runto T [NAME]: run the machine to T emulated seconds. Stops on the way (the program's load) end a
# run_until early, so it is asked again while the clock moves on; 10 calls in a row without that is
# a halt. The writer (from the boot) and the checker (from the reset) each have LIMIT seconds of
# the host's time, and a call still going then is cut off (NAME, if given, names the screenshot
# taken then; default end). False if the machine does not get to T, with STOPPED saying why: the
# guest halted, the emulator exited, or the time ran out. copperline-ctl prints each message as one
# line of JSON; the reply is the one with "result".
runto(){
  k=0; now=
  while [ $k -lt 10 ]; do
    left=$(( DEADLINE - $(date +%s) ))
    if [ $left -le 0 ]; then                   # a run that hangs cannot be trusted further
      shot $2; kill9
      STOPPED="out of time ($LIMIT seconds of the host's) short of $1 seconds, at ${now:-?} (a slow host, or a hang)"
      return 1
    fi
    r=$(ctl run_until "{\"seconds\":$1}" 2>> $R/err.txt |
        grep '"result"' | tail -1 | sed -n 's/.*"seconds": *\([0-9.]*\).*/\1/p')
    if [ -n "$r" ]; then
      case $(awk -v a="$r" -v p="$now" -v b=$1 'BEGIN { print (a+0 >= b-0.05) ? "there" : (p == "" || a+0 > p+0) ? "on" : "still" }') in
        there) return 0;; on) k=0;; *) k=$((k+1));;
      esac
      now=$r
    else k=$((k+1)); fi
    kill -0 $pid 2>/dev/null || { STOPPED="the emulator exited, at ${now:-?} seconds"; return 1; }
  done
  if [ -n "$now" ]; then STOPPED="the guest halted at $now seconds"
  else STOPPED="no reply from the emulator that gave a time"; fi
  return 1
}
# the "see ..." words for a verdict: the screenshots taken, and the emulator's errors
seeing(){ w=; for f in write end; do [ -f $R/$f.png ] && w="$w$R/$f.png, "; done; echo "$w$R/err.txt"; }
# the writer's setup line: SETUP its result code, LEVEL the synchronous level it had (0 OFF, 1 NORMAL,
# 2 FULL, 3 EXTRA); both empty if it never got that far. BADLEVEL is set if
# the setup worked at a level this test does not model.
setupline(){
  SETUP=; LEVEL=; BADLEVEL=
  read -r _ SETUP _ LEVEL _ <<END
$(grep -m1 '^setup' $R/write.log 2>/dev/null)
END
  [ "$SETUP" = 0 ] && case $LEVEL in 2|3) ;; *) BADLEVEL="UNSUPPORTED synchronous level '$LEVEL' (FULL or EXTRA only)";; esac
}

for fs in $FS; do
  liar=0; case " $LIARS " in *" $fs "*) liar=1;; esac

  # The control run: the library's commits must work on this file system.
  if boot control $fs; then
    stopped=0; runto 20 write || { stopped=1; shot write; }
    stop
    setupline
    ncommit=$(grep -c '^committed' $R/write.log 2>/dev/null); ncommit=${ncommit:-0}
    nfailed=$(grep -c '^failed' $R/write.log 2>/dev/null); nfailed=${nfailed:-0}
    if [ $stopped = 1 ]; then
      verdict="CONTROL RUN DID NOT FINISH: $STOPPED (see $(seeing))"
    elif [ "$SETUP" != 0 ]; then verdict="CONTROL FAILED: setup ${SETUP:-never ran} ($(head -1 $R/write.log 2>/dev/null))"
    elif [ -n "$BADLEVEL" ]; then verdict="CONTROL FAILED: $BADLEVEL"
    elif [ "$nfailed" -gt 0 ]; then verdict="CONTROL FAILED: $nfailed commits failed ($(grep -m1 '^failed' $R/write.log))"
    elif [ "$ncommit" -lt 5 ]; then verdict="CONTROL FAILED: only $ncommit commits by 20 seconds after power-on"
    elif [ "$LEVEL" = 2 ]; then verdict="ok (no flush of the journal's deletion to check at FULL)"
    else verdict="ok"; fi
    printf '%-8s %-5s %-5s control, no fault: %d commits, %d failed => %s\n' $TARGET $SYNC $fs $ncommit $nfailed "$verdict"
  else
    verdict="copperline did not start (see $R/err.txt)"; echo "$TARGET $SYNC $fs control: $verdict"
  fi
  count "$verdict"

  for n in $CUTS; do
    boot $n $fs || { echo "$TARGET $SYNC $fs cut after $n writes: copperline did not start (see $R/err.txt)"; count fail; continue; }
    ctl disk.fault.set "{\"target\":$DISK,\"seed\":$n,\"id\":\"crash\",\"policy\":{\"on_clear\":\"drop\",\"rules\":[{\"op\":\"write\",\"after\":{\"writes\":$n},\"action\":\"cut\"}]}}" 2>> $R/err.txt \
      | grep -q '"result"' || { echo "$TARGET $SYNC $fs cut after $n writes: the fault could not be set on $TARGET (see $R/err.txt)"; stop; count fail; continue; }
    # run until the cut has happened
    t=0; cut=no; halted=; chalted=; after=
    while [ $t -lt 900 ]; do
      t=$((t+5)); runto $t write || { halted=$STOPPED; break; }
      ctl disk.fault.stats "{\"target\":$DISK}" | grep -q '"cut": *true' && { cut=yes; break; }
    done
    [ -z "$halted" ] && { t=$((t+3)); runto $t write || halted=$STOPPED; }   # a little longer
    ctl disk.fault.stats "{\"target\":$DISK}" > $R/stats.json 2>&1
    alive=; kill -0 $pid 2>/dev/null && alive=1
    if grep -q '"cut": *true' $R/stats.json; then cut=yes
    elif [ $cut = no ] && [ -z "$alive" ]; then cut=unknown; fi
    [ -n "$halted" ] && shot write
    # A stop after the cut fails the run (it may be the library crashing on the failed writes), but
    # if the emulator is still there the machine is reset and checked, for the database's result.
    if [ -n "$halted" ] && [ $cut = yes ] && [ -n "$alive" ]; then after=$halted; halted=; fi
    if [ -z "$halted" ]; then                            # the power comes back, and the checker runs
      DEADLINE=$(( $(date +%s) + LIMIT ))                # the checker's own time
      ctl disk.fault.clear "{\"target\":$DISK}" > /dev/null
      ctl machine.reset '{"kind":"cold"}' > /dev/null
      while [ $t -lt 1800 ] && ! grep -q '^check:' $R/check.log 2>/dev/null; do
        t=$((t+5)); runto $t || { chalted=$STOPPED; break; }
      done
      grep -q '^check:' $R/check.log 2>/dev/null || shot
    fi
    stop
    committed=$(grep '^committed' $R/write.log 2>/dev/null | tail -1 | cut -d' ' -f2)
    line=$(grep '^check:' $R/check.log 2>/dev/null)
    # Counter and rows -1: the tables are not there (the setup had not committed). "integrity none":
    # no database file, right only if nothing was committed (on a liar, the file system's). At FULL
    # the last commit may be rolled back. On a liar any number may be missing, the database having
    # to be consistent all the same (see LIARS); otherwise nothing may be missing.
    setupline
    verdict=$(echo "$line" | awk -v c=${committed:-0} -v full=$([ "$LEVEL" = 2 ] && echo 1 || echo 0) -v liar=$liar '{
      ic=$3; sub(";","",ic); n=$5+0; rows=$7+0; last=$9+0; c+=0;
      if (n<0 && rows<0) { n=0; rows=0; last=0 }
      if (ic=="none") { if (c==0) print "ok (no database, and nothing was committed)"; else if (liar) print "fs: lost the database file, " c " reported committed (on a liar)"; else print "MISSING"; exit }
      if (ic!="ok") print "CORRUPT"; else if (n!=rows) print "INCONSISTENT"
      else if (rows!=last) print "GAP";
      else if (last==c-1 && full) print "ok (the last commit rolled back, as FULL allows)";
      else if (last<c && liar) print "fs: lost " c-last " reported committed (on a liar; consistent)";
      else if (last<c) print "LOST " c-last;
      else print "ok" }')
    [ -n "$line" ] || verdict="NO CHECK (see $(seeing))"
    if [ -n "$halted" ]; then
      case $cut in yes) when="after";; no) when="before";; *) when="(unknown whether before or after)";; esac
      verdict="WRITER'S RUN DID NOT FINISH $when the cut: $halted (see $(seeing)); $verdict"
    elif [ -n "$chalted" ]; then verdict="CHECKER'S RUN DID NOT FINISH: $chalted (see $(seeing)); $verdict"
    elif [ $cut = no ]; then
      if [ -z "$SETUP" ]; then verdict="NO CUT (the writer never set up: $(head -1 $R/write.log 2>/dev/null || echo no log)); $verdict"
      elif [ "$SETUP" != 0 ]; then verdict="NO CUT (the writer's setup failed: $(head -1 $R/write.log)); $verdict"
      elif grep -q 'giving up' $R/write.log 2>/dev/null; then verdict="NO CUT (the writer gave up first); $verdict"
      else verdict="NO CUT (fewer than $n writes in 900 seconds); $verdict"; fi
    fi
    err=$(grep '^error:' $R/check.log 2>/dev/null); [ -n "$err" ] && verdict="$verdict; $err"
    if grep -q '^volume: validating' $R/check.log 2>/dev/null; then
      # FFS could not repair its volume: the file system's, if the checker finished
      if [ $cut = yes ] && [ -n "$line" ] && [ -z "$chalted$after" ]; then verdict="fs: volume not validated (underneath: $verdict)"
      else verdict="$verdict; volume not validated"; fi
    fi
    [ -n "$after" ] && verdict="WRITER'S RUN DID NOT FINISH after the cut: $after (see $(seeing)); $verdict"
    [ -n "$BADLEVEL" ] && verdict="$BADLEVEL; $verdict"   # last, so nothing relabels it; SYNC is checked above
    printf '%-8s %-5s %-5s cut after %4d writes: last committed %4s; %s => %s\n' $TARGET $SYNC $fs $n "${committed:--}" "${line#check: }" "$verdict"
    count "$verdict"
  done
done
echo "$TARGET $SYNC: $pass passed, $fsfail the file system's, $fail failed"
[ $fail -eq 0 ]
