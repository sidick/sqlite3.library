#!/bin/sh
# One sqllogictest script through the 68k runner under volamos (verify mode), in its own scratch volume.
# Prints "pass" or "FAIL", the script, the exit code, seconds taken, and the runner's last line.
f=$1; ROOT=$2; T=$3; O=$4
id=$(echo "${f#$T/}" | tr '/' '_'); d=$O/$id.d; mkdir -p $d
start=$(date +%s)
volamos --cpu 68020 --stack 256K --ram 64M --jit -V T:$T -V W:$d $ROOT/build/amiga/slt --verify --connection W:slt.db "T:${f#$T/}" > $O/$id.out 2>&1
rc=$?
rm -rf $d
if [ $rc -eq 0 ] && grep -q '^0 errors out of ' $O/$id.out; then r=pass; else r=FAIL; fi
printf '%s %s rc=%d %ss %s\n' $r "${f#$T/}" $rc $(( $(date +%s) - start )) "$(tail -1 $O/$id.out | cut -c1-90)"
