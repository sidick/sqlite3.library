#!/bin/sh
# Reproduce the PFS3 and SFS flush reports (upstream/pfs3-flush.md, upstream/sfs-flush.md): run flushprobe on a
# partition of the disk research/phase0/fs-matrix.sh built, cut the disk under it after CUT device writes, and
# print, every 10 ms of emulated time around the cut, the disk's request counts next to the probe's log.
#   WORK   the directory fs-matrix.sh built (fs.hdf, fs.toml)
#   FS     partitions to run on (default: PFS0 SFS0)
#   CUT    device writes before the cut (default 30)
#   MODE   cut (default): a power cut, after which Copperline fails every request without counting it; or
#          error: every write after the first CUT fails with "not ready" and is counted, which shows
#          whether the file system still sends writes to the disk
#   OUT    where each run's files go (default $WORK/flushprobe)
: ${WORK:?directory where research/phase0/fs-matrix.sh built fs.hdf and fs.toml} ${FS:=PFS0 SFS0} ${CUT:=30}
: ${MODE:=cut} ${OUT:=$WORK/flushprobe} ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2}
HERE=$(cd "$(dirname "$0")/.." && pwd); cd "$HERE" || exit 1
make -f Makefile.amiga build/amiga/launcher > /dev/null || exit 1
mkdir -p $OUT && $TOOLCHAIN/bin/m68k-amigaos-gcc -Os -m68020-60 -noixemul -Wall -o $OUT/flushprobe upstream/flushprobe.c || exit 1
IDE='{"kind":"ide","unit":0}'
counts(){ tr -d '\n ' | grep -o '"\(cut\|requests\|reads\|writes\|flushes\|errored\)":[a-z0-9]*' | tr '\n' ' '; }
for fs in $FS; do
  R=$OUT/$fs; rm -rf $R; mkdir -p $R
  cp $OUT/flushprobe build/amiga/launcher $WORK/fs.hdf $R/
  sed "s#^master = .*#master = \"$R/fs.hdf\"#" $WORK/fs.toml > $R/fs.toml
  copperline --config $R/fs.toml --noaudio --run $R/launcher --run-args "RunProg:flushprobe $fs:probe.bin" \
    --run-stack 8192 --control 127.0.0.1:0 --control-info $R/ccp.json 2> $R/err.txt & pid=$!
  i=0; while [ ! -s $R/ccp.json ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
  ctl(){ copperline-ctl --info $R/ccp.json "$@"; }
  case $MODE in
    error) action='"action":"error","code":"not_ready"';;
    *)     action='"action":"cut"';;
  esac
  ctl disk.fault.set "{\"target\":$IDE,\"id\":\"c\",\"policy\":{\"rules\":[{\"op\":\"write\",\"after\":{\"writes\":$CUT},$action}]}}" > /dev/null
  echo "== $fs ($MODE after $CUT writes)"
  # every 10 ms from 2.5 s to 5 s, printing a line whenever the counts or the log change
  prev=; t=250
  while [ $t -lt 500 ]; do
    t=$((t+1)); ctl run_until "{\"seconds\":$(printf '%d.%02d' $((t/100)) $((t%100)))}" > /dev/null
    c=$(ctl disk.fault.stats "{\"target\":$IDE}" | counts)
    l=$(tail -1 $R/probe.log 2>/dev/null)
    [ "$c$l" != "$prev" ] && { printf 't=%d.%02d %s| %s\n' $((t/100)) $((t%100)) "$c" "$l"; prev="$c$l"; }
  done
  ctl run_until '{"seconds":40}' > /dev/null
  echo "-- at 40 s: $(ctl disk.fault.stats "{\"target\":$IDE}" | counts)"
  ctl disk.fault.stats "{\"target\":$IDE}" > $R/stats.json
  ctl capture.screenshot "{\"path\":\"$R/end.png\"}" > /dev/null
  echo "-- probe.log ($R/probe.log), screen at 40 s: $R/end.png"; cat $R/probe.log
  ctl shutdown > /dev/null 2>&1; wait $pid
done
