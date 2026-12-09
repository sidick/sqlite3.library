#!/bin/sh
# Run the speedtest1 variants under volamos with cycle-derived time, one process per (machine, build, testset).
# MATHLIBS must hold a real 68k mathieeedoubbas.library: volamos's native one costs zero emulated
# cycles, which would make the soft-float builds look free.
: ${OUT:?directory holding speedtest1-*} ${MATHLIBS:?directory holding a real mathieeedoubbas.library} ${JOBS:=8}
cd "$OUT" && mkdir -p runs
MODEL="--cache --mem-wait a3640"
{
for t in main:5 fp:2 json:5; do
  for b in soft-Os soft-O2;               do echo "030 $b $t --cpu 68030 --no-fpu --clock-mhz 25"; done
  for b in soft-Os soft-O2 fpu-Os fpu-O2; do echo "030fpu $b $t --cpu 68030 --fpu --clock-mhz 25"; done
  for b in soft-Os soft-O2 fpu-Os fpu-O2; do echo "060 $b $t --cpu 68060 --clock-mhz 50"; done
done
} | xargs -P $JOBS -L 1 sh -c 'm=$0; b=$1; ts=${2%%:*}; sz=${2#*:}; shift 2
  volamos "$@" '"$MODEL"' --stack 256K --ram 64M --libs-dir '"$MATHLIBS"' speedtest1-$b --size $sz --testset $ts :memory: > runs/$m.$b.$ts.txt 2>&1'
for f in runs/*.txt; do printf '%-28s %s\n' "$(basename $f .txt)" "$(grep TOTAL $f | sed 's/.*\.\.\. *//')"; done
