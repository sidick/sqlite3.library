#!/bin/sh
# Run sqllogictest scripts through the 68k runner under volamos, several at once.
#   slt-amiga.sh [STEP [JOBS]]    every STEPth script of the corpus (1 = all)
ROOT=$(cd "$(dirname "$0")/.." && pwd); T=$ROOT/third_party/sqllogictest/test; O=$ROOT/build/slt-amiga
STEP=${1:-5}; JOBS=${2:-8}
rm -rf $O; mkdir -p $O
find $T -name '*.test' | sort | awk -v s=$STEP 'NR % s == 0' > $O/list
xargs -P $JOBS -I{} sh $ROOT/tools/slt-amiga-one.sh {} $ROOT $T $O < $O/list > $O/results.txt
echo "$(grep -c '^pass' $O/results.txt) passed, $(grep -c '^FAIL' $O/results.txt) failed, of $(wc -l < $O/list) scripts"
grep '^FAIL' $O/results.txt | head -20
