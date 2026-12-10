#!/bin/sh
# Reproduce upstream/scsi-device-write-errors.md: run devprobe on a blank disk with nothing mounted, with
# Copperline failing every request to the block it uses (LBA 64), and print what the device returned
# next to the drive's own counts.
#   REQ      what devprobe sends: write (default), write64, nsdwrite64, scsiwrite, read or query
#   MACHINE  A1200 (default, IDE), A3000 (SCSI), or copperhf (an A1200 with Copperline's copperhf.device)
#   ROM      Kickstart ROM (default: 3.1 for the machine)
#   OP       write (default), read or any: which requests fail
#   ACTION   error (default): each fails with CODE; or cut: a power cut, after which every request fails
#   CODE     media (default), not_ready, aborted, ...: how they fail, for ACTION=error
#   OUT      where the run's files go (default: a new directory under /tmp)
: ${REQ:=write} ${MACHINE:=A1200} ${OP:=write} ${ACTION:=error} ${CODE:=media}
case $MACHINE in
  A3000) : ${ROM:=$HOME/kicksmash32/amiga-os-310-a3000.rom};;
  *)     : ${ROM:=$HOME/src/volamos/assets/amiga-os-310-a1200.rom};;
esac
: ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2}
HERE=$(cd "$(dirname "$0")/.." && pwd); cd "$HERE" || exit 1
OUT=${OUT:-$(mktemp -d /tmp/devprobe.XXXXXX)}; mkdir -p "$OUT" || exit 1
make -f Makefile.amiga build/amiga/launcher > /dev/null || exit 1
dev=scsi.device
case $MACHINE in
  A1200)    target=ide;      bus="[ide]
master = \"$OUT/blank.hdf\"";;
  A3000)    target=scsi;     bus="[scsi]
controller = \"a3000\"
unit0 = \"$OUT/blank.hdf\"";;
  copperhf) target=copperhf; dev=copperhf.device; bus="[copperhf]
unit0 = \"$OUT/blank.hdf\"";;
  *)        echo "MACHINE=$MACHINE: A1200, A3000 or copperhf"; exit 1;;
esac
case $REQ in query|write|write64|nsdwrite64|scsiwrite|read) ;; *) echo "REQ=$REQ: query, write, write64, nsdwrite64, scsiwrite or read"; exit 1;; esac
case $ACTION in
  error) act="\"action\":\"error\",\"code\":\"$CODE\""; how="error $CODE";;
  cut)   act='"action":"cut"'; how=cut;;
  *)     echo "ACTION=$ACTION: error or cut"; exit 1;;
esac
model=$MACHINE; [ "$MACHINE" = copperhf ] && model=A1200
"$TOOLCHAIN/bin/m68k-amigaos-gcc" -Os -m68020-60 -noixemul -Wall -o "$OUT/devprobe" upstream/devprobe.c || exit 1
cp build/amiga/launcher "$OUT/" || exit 1
dd if=/dev/zero of="$OUT/blank.hdf" bs=1048576 count=8 2>/dev/null
printf 'rom = "%s"\n[machine]\nmodel = "%s"\n[memory]\nfast = "8M"\n%s\n' "$ROM" "$model" "$bus" > "$OUT/m.toml"
rm -f "$OUT/ccp.json" "$OUT/probe.log"
copperline --config "$OUT/m.toml" --noaudio --run "$OUT/launcher" --run-args "RunProg:devprobe $REQ $dev" \
  --control 127.0.0.1:0 --control-info "$OUT/ccp.json" 2> "$OUT/err.txt" & pid=$!
ctl(){ perl -e 'alarm shift; exec @ARGV' 60 copperline-ctl --info "$OUT/ccp.json" "$@"; }
stop(){ ctl shutdown > /dev/null 2>&1; sleep 1; kill -9 $pid 2>/dev/null; wait $pid 2>/dev/null; }
i=0; while [ ! -s "$OUT/ccp.json" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
[ -s "$OUT/ccp.json" ] || { echo "the emulator did not start (see $OUT/err.txt)"; stop; exit 1; }
T="{\"kind\":\"$target\",\"unit\":0}"
ctl disk.fault.set "{\"target\":$T,\"id\":\"p\",\"policy\":{\"rules\":[{\"op\":\"$OP\",\"lba\":{\"from\":64,\"to\":64},$act}]}}" \
  | grep -q '"result"' || { echo "could not inject the fault"; stop; exit 1; }
# step a second at a time until the probe has finished (one long run_until can stop early)
t=0; while [ $t -lt 40 ]; do t=$((t+1)); ctl run_until "{\"seconds\":$t}" > /dev/null; grep -q '^\(done\|cannot open\|out of memory\|unknown request\)' "$OUT/probe.log" 2>/dev/null && break; done
echo "== $MACHINE, $(basename "$ROM"), $REQ, $OP fails ($how); the drive's counts: $(ctl disk.fault.stats "{\"target\":$T}" | tr -d '\n ' | grep -o '"\(cut\|reads\|writes\|errored\)":[a-z0-9]*' | tr '\n' ' ')"
stop
grep -q '^done' "$OUT/probe.log" 2>/dev/null || { echo "the probe did not finish (see $OUT)"; cat "$OUT/probe.log" 2>/dev/null; exit 1; }
cat "$OUT/probe.log"
