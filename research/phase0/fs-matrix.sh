#!/bin/sh
# Run fsprobe on real file systems under real Kickstart 3.1 in Copperline: RAM:, an FFS floppy, and
# FFS, PFS3 and SFS hard disk partitions. Builds the disk images, runs one headless session per
# volume, and prints the results side by side.
#   WORK       empty or fresh directory for images and logs (required)
#   ROM        Kickstart ROM (default: volamos's A1200 3.1, 40.68)
#   FORMAT     AmigaDOS Format command (from a Workbench 3.x install)
#   PFS3, SFS  handler binaries (pfs3aio, and SmartFilesystem from AmigaOS3.x/L)
: ${WORK:?work directory} ${FORMAT:=$HOME/amiga/wb314/full/System/Format} ${PFS3:?pfs3aio binary} ${SFS:?SmartFilesystem 68k binary}
: ${ROM:=$HOME/src/volamos/assets/amiga-os-310-a1200.rom} ${TOOLCHAIN:=/opt/m68k-amigaos-gcc-16.2}
# abs PATH: PATH made absolute (the script changes directory, and WORK and ROM go into TOML)
abs(){ (CDPATH= cd -- "$(dirname -- "$1")" > /dev/null && printf '%s/%s\n' "$(pwd -P)" "$(basename -- "$1")"); }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" > /dev/null && pwd -P); mkdir -p "$WORK/run" || exit 1
WORK=$(CDPATH= cd -- "$WORK" > /dev/null && pwd -P) && ROM=$(abs "$ROM") && FORMAT=$(abs "$FORMAT") &&
  PFS3=$(abs "$PFS3") && SFS=$(abs "$SFS") || exit 1
# checked as absolute, the form they are written in: the crash test's rule for WORK, and for ROM no
# quote, backslash or control character (TOML strings)
case $WORK in *[!A-Za-z0-9/._+,:@=-]*) echo "WORK=$WORK: letters, digits and / . _ + , : @ = - only"; exit 1;; esac
case $ROM in *[\"\\[:cntrl:]]*) echo "ROM=$ROM: no quote, backslash or control character"; exit 1;; esac
cd "$WORK" || exit 1
rm -f run/*.log fs.hdf ffs.adf fs-base.toml fs.toml
$TOOLCHAIN/bin/m68k-amigaos-gcc -Os -m68020-60 -noixemul -o run/fsprobe "$HERE/fsprobe.c" || exit 1
cp "$FORMAT" run/Format; printf '\n\n\n\n\n\n' > run/yes.txt
# SFS needs a bigger RDB area than the default for both handlers to fit
rdbtool fs.hdf create size=32Mi + init rdb_cyls=12 + add size=33% name=FFS0 dostype=DOS3 \
  + add size=33% name=PFS0 dostype=0x50465303 + fill name=SFS0 dostype=0x53465300 \
  + fsadd "$PFS3" dostype=0x50465303 version=3.1 + fsadd "$SFS" dostype=0x53465300 version=1.279 > /dev/null || exit 1
xdftool fs.hdf open part=FFS0 + format FFS0 ffs+intl > /dev/null || exit 1
xdftool ffs.adf create + format FLOPPYFFS ffs > /dev/null || exit 1
# fs-base.toml is the machine without its disks (tools/test-crash-on-amigaos.sh adds its own hard
# disk); fs.toml adds the floppy and the IDE disk
cat > fs-base.toml <<EOT
rom = "$ROM"
[machine]
model = "A1200"
[memory]
fast = "8M"
[floppy]
drives = 2
speed = 0
EOT
cp fs-base.toml fs.toml
cat >> fs.toml <<EOT
[floppy.df1]
path = "$WORK/ffs.adf"
write_protected = false
[ide]
master = "$WORK/fs.hdf"
EOT
probe() { n=$1; shift   # Copperline's exit status 4 means the program never returned (e.g. a requester)
  copperline --config fs.toml --noaudio --run run/fsprobe --run-args "$* RunProg:$n.log" --exit-on-return \
    --screenshot-after 300 "$WORK/end-$n.png" > /dev/null 2> "cl-$n.err"; echo "$n: exit $?"; }
probe ram RAM:; probe df1 DF1:; probe ffs0 FFS0:; probe pfs0 -f PFS0:; probe sfs0 -f SFS0:
python3 - <<'EOT'
import re
names = ['ram', 'df1', 'ffs0', 'pfs0', 'sfs0']; rows = {}; order = []
for n in names:
    for ln in open(f'run/{n}.log', encoding='latin1'):
        ln = ln.rstrip('\n')
        if ln.startswith('==') or ln.startswith('format:'): continue
        m = re.match(r'^(.{52}) (.*)$', ln); k, v = m.group(1).strip(), re.sub(r'\s+IoErr=(\d+)', r' [\1]', m.group(2).strip())
        if k not in rows: rows[k] = {}; order.append(k)
        rows[k][n] = v
print('%-48s' % 'check', *['%-22s' % n for n in names])
for k in order: print('%-48s' % k[:48], *['%-22s' % rows[k].get(n, '-')[:22] for n in names])
EOT
