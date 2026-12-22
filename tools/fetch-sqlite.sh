#!/bin/sh
# Fetch the pinned SQLite amalgamation into third_party/sqlite and verify its hash.
# The amalgamation is used exactly as published; we never patch it.
set -e
cd "$(dirname "$0")/.."
. ./SQLITE_VERSION           # SQLITE_YEAR, SQLITE_NUM, SQLITE_SHA3
dest=third_party/sqlite
sums() { (cd $dest && openssl dgst -sha3-256 sqlite3.c sqlite3.h sqlite3ext.h shell.c); }
if [ -f $dest/.sums ] && [ "$(cat $dest/.version 2>/dev/null)" = "$SQLITE_NUM" ]; then
  [ "$(sums 2>/dev/null)" = "$(cat $dest/.sums)" ] && exit 0
  echo "the files in $dest are not as published: unpacking them again" >&2
fi
mkdir -p $dest third_party/.dl
zip=third_party/.dl/sqlite-amalgamation-$SQLITE_NUM.zip
ziphash() { openssl dgst -sha3-256 $zip | awk '{print $NF}'; }
[ -f $zip ] && [ "$(ziphash)" = "$SQLITE_SHA3" ] ||
  curl -sS -L -o $zip https://sqlite.org/$SQLITE_YEAR/sqlite-amalgamation-$SQLITE_NUM.zip
got=$(ziphash)
[ "$got" = "$SQLITE_SHA3" ] || { echo "hash mismatch for $zip: $got" >&2; rm -f $zip; exit 1; }
python3 - $zip $dest <<'EOF'
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    for i in z.infolist():
        if not i.is_dir():
            with open(os.path.join(sys.argv[2], os.path.basename(i.filename)), "wb") as f:
                f.write(z.read(i))
EOF
sums > $dest/.sums
echo $SQLITE_NUM > $dest/.version
echo "SQLite $SQLITE_NUM fetched into $dest"
