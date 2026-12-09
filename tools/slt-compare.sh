#!/bin/sh
# Run every .test script under a directory through both runners (stock SQLite, ours) in verify
# mode, with a database file for each, and require identical output. Usage: slt-compare.sh BUILDDIR TESTDIR
B=$1; T=$2; n=0; bad=0
for f in $(find $T -name '*.test' | sort); do
  n=$((n+1)); name=$(echo $f | tr '/' '_')
  rm -f $B/db-stock $B/db-amiga
  $B/runner-stock --verify --connection $B/db-stock $f > $B/out-stock.txt 2>&1; rs=$?
  $B/runner-amiga --verify --connection $B/db-amiga $f > $B/out-amiga.txt 2>&1; ra=$?
  # The runner prints the database name in some messages; normalise it.
  sed -e "s|$B/db-stock|DB|g" $B/out-stock.txt > $B/n-stock.txt; sed -e "s|$B/db-amiga|DB|g" $B/out-amiga.txt > $B/n-amiga.txt
  if [ $rs -eq $ra ] && cmp -s $B/n-stock.txt $B/n-amiga.txt; then
    printf 'same   %-60s exit %d, %s lines\n' "${f#$T/}" $rs "$(wc -l < $B/n-stock.txt | tr -d ' ')"
  else
    bad=$((bad+1)); printf 'DIFFER %-60s stock exit %d, ours exit %d\n' "${f#$T/}" $rs $ra
    diff $B/n-stock.txt $B/n-amiga.txt | head -5
  fi
done
echo "$n scripts, $bad differ"
[ $bad -eq 0 ]
