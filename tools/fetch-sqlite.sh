#!/bin/sh
# Fetch the pinned SQLite amalgamation into third_party/sqlite and verify its hash.
# The amalgamation is used exactly as published; we never patch it.
set -e
cd "$(dirname "$0")/.."
. ./SQLITE_VERSION           # SQLITE_YEAR, SQLITE_NUM, SQLITE_SHA3
dest=third_party/sqlite
[ -f $dest/sqlite3.c ] && [ "$(cat $dest/.version 2>/dev/null)" = "$SQLITE_NUM" ] && exit 0
mkdir -p $dest third_party/.dl
zip=third_party/.dl/sqlite-amalgamation-$SQLITE_NUM.zip
curl -sS -L -o $zip https://sqlite.org/$SQLITE_YEAR/sqlite-amalgamation-$SQLITE_NUM.zip
got=$(openssl dgst -sha3-256 $zip | awk '{print $NF}')
[ "$got" = "$SQLITE_SHA3" ] || { echo "hash mismatch for $zip: $got" >&2; rm -f $zip; exit 1; }
unzip -qo -j $zip -d $dest
echo $SQLITE_NUM > $dest/.version
echo "SQLite $SQLITE_NUM fetched into $dest"
