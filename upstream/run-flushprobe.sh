#!/bin/sh
# Show what a file system's flush reports when device writes fail (upstream/scsi-device-write-errors.md, and the
# superseded upstream/pfs3-flush.md and upstream/sfs-flush.md): run flushprobe on a
# partition of the disk research/phase0/fs-matrix.sh built, cut the disk under it after CUT device writes, and
# print, every 10 ms of emulated time, the disk's request counts next to the probe's log.
#   WORK   the directory fs-matrix.sh built (fs.hdf, fs.toml)
#   FS     partitions to run on (default: PFS0 SFS0)
#   CUT    device writes before the cut (default 30)
#   MODE   cut (default): a power cut, after which Copperline fails every request without counting it; or
#          error: every write after the first CUT fails with "not ready" and is counted, which shows
#          whether the file system still sends writes to the disk
#   OUT    where each run's files go (default $WORK/flushprobe)
#   TARGET ide (default): the A1200's IDE through the ROM's scsi.device; or copperhf: the same disk on
#          Copperline's copperhf.device. The ROM's scsi.device returns success for a CMD_WRITE the disk
#          failed (upstream/devprobe.c), so only on copperhf does a file system see its writes fail
: ${WORK:?directory where research/phase0/fs-matrix.sh built fs.hdf and fs.toml} ${FS:=PFS0 SFS0} ${CUT:=30}
: ${MODE:=cut} ${OUT:=$WORK/flushprobe} ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2} ${TARGET:=ide}
HERE=$(cd "$(dirname "$0")/.." && pwd); cd "$HERE" || exit 1
make -f Makefile.amiga build/amiga/launcher > /dev/null || exit 1
mkdir -p "$OUT" && "$TOOLCHAIN/bin/m68k-amigaos-gcc" -Os -m68020-60 -noixemul -Wall -o "$OUT/flushprobe" upstream/flushprobe.c || exit 1
case $TARGET in
  ide|copperhf) T="{\"kind\":\"$TARGET\",\"unit\":0}";;
  *)            echo "TARGET=$TARGET: ide or copperhf"; exit 1;;
esac
counts(){ tr -d '\n ' | grep -o '"\(cut\|requests\|reads\|writes\|flushes\|errored\)":[a-z0-9]*' | tr '\n' ' '; }
case $MODE in
  error) action='"action":"error","code":"not_ready"';;
  cut)   action='"action":"cut"';;
  *)     echo "MODE=$MODE: cut or error"; exit 1;;
esac
fail=0
for fs in $FS; do
  R="$OUT/$fs"; rm -rf "$R"; mkdir -p "$R" || exit 1
  cp "$OUT/flushprobe" build/amiga/launcher "$WORK/fs.hdf" "$R/" || exit 1
  if [ "$TARGET" = copperhf ]; then
    sed -e 's#^\[ide\]#[copperhf]#' -e "s#^master = .*#unit0 = \"$R/fs.hdf\"#" "$WORK/fs.toml" > "$R/fs.toml"
  else
    sed "s#^master = .*#master = \"$R/fs.hdf\"#" "$WORK/fs.toml" > "$R/fs.toml"
  fi
  copperline --config "$R/fs.toml" --noaudio --run "$R/launcher" --run-args "RunProg:flushprobe $fs:probe.bin" \
    --run-stack 8192 --control 127.0.0.1:0 --control-info "$R/ccp.json" 2> "$R/err.txt" & pid=$!
  # every call to the emulator is cut off after 60 s, so a wedged one cannot hang the script
  ctl(){ perl -e 'alarm shift; exec @ARGV' 60 copperline-ctl --info "$R/ccp.json" "$@"; }
  stop(){ ctl shutdown > /dev/null 2>&1; sleep 1; kill -9 $pid 2>/dev/null; wait $pid 2>/dev/null; }
  i=0; while [ ! -s "$R/ccp.json" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
  [ -s "$R/ccp.json" ] || { echo "== $fs: the emulator did not start (see $R/err.txt)"; stop; fail=1; continue; }
  # a run without the fault would look just like a flush that hides failed writes, so make sure it is in place
  ctl disk.fault.set "{\"target\":$T,\"id\":\"c\",\"policy\":{\"rules\":[{\"op\":\"write\",\"after\":{\"writes\":$CUT},$action}]}}" \
    | grep -q '"result"' || { echo "== $fs: could not inject the fault"; stop; fail=1; continue; }
  echo "== $fs on $TARGET ($MODE after $CUT writes)"
  # the probe cannot write before 2 s: get there in one step, then every 10 ms print a line whenever the
  # counts or the log change, until 1.5 s after the fault strikes, or 30 s if it never does
  ctl run_until '{"seconds":2}' > /dev/null
  prev=; t=200; end=3000; struck=; why=
  while [ $t -lt $end ]; do
    t=$((t+1))
    ctl run_until "{\"seconds\":$(printf '%d.%02d' $((t/100)) $((t%100)))}" > /dev/null || { why="the emulator stopped answering at $(printf '%d.%02d' $((t/100)) $((t%100))) s"; break; }
    c=$(ctl disk.fault.stats "{\"target\":$T}" | counts)
    l=$(tail -1 "$R/probe.log" 2>/dev/null)
    [ "$c$l" != "$prev" ] && { printf 't=%d.%02d %s| %s\n' $((t/100)) $((t%100)) "$c" "$l"; prev="$c$l"; }
    [ -z "$struck" ] && case $c in *'"cut":true'*|*'"errored":'[1-9]*) struck=$t; end=$((t+150));; esac
  done
  if [ -n "$why" ]; then echo "-- $why"; fail=1
  elif [ -z "$struck" ]; then
    if [ -s "$R/probe.log" ]; then echo "-- the fault never struck: no write past the first $CUT by 30 s"
    else echo "-- the probe wrote no log by 30 s: it did not run (see $R/end.png)"; fi
    fail=1
  fi
  ctl run_until '{"seconds":40}' > /dev/null
  echo "-- at 40 s: $(ctl disk.fault.stats "{\"target\":$T}" | counts)"
  ctl disk.fault.stats "{\"target\":$T}" > "$R/stats.json"
  ctl capture.screenshot "{\"path\":\"$R/end.png\"}" > /dev/null
  echo "-- probe.log ($R/probe.log), screen at 40 s: $R/end.png"; cat "$R/probe.log" 2>/dev/null; echo   # its last line may be cut short
  stop
done
exit $fail
