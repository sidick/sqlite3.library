#!/usr/bin/env python3
"""check-sqlite.py - is there a newer SQLite than the one in SQLITE_VERSION?

Reads the product list that sqlite.org's download page has for scripts. If its
amalgamation is newer than ours, prints the title and text of an issue about it,
with the new values for SQLITE_VERSION. With --create, opens that issue with gh,
unless there is one with the same title, open or closed.

It fails if the page has no such list or an amalgamation line it cannot read, so
that a change to the page does not look like "nothing new", and if the version we
have is listed with another hash.

Usage: check-sqlite.py [--page FILE] [--create]
  --page FILE   read a saved page instead of sqlite.org's
"""
import argparse
import http.client
import json
import os
import re
import subprocess
import sys
import time
import urllib.request

PAGE = "https://sqlite.org/download.html"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# PRODUCT,VERSION,RELATIVE-URL,SIZE-IN-BYTES,SHA3-HASH, and perhaps more columns one day
PRODUCT = re.compile(r"PRODUCT,(\d+)\.(\d+)\.(\d+),(\d{4})/sqlite-amalgamation-(\d{7})\.zip,\d+,([0-9a-f]{64})(?:,.*)?")

NEW_MINOR = "This is a new minor version, so the library becomes {minor}.0, and can have new functions."
NEW_PATCH = """\
This is a patch release of the minor version we have, so the library stays at version {minor}, with one more in
`LIB_REVISION` and no new functions."""

BODY = """\
SQLite {version} has been released. We have {ours}.

[Release notes]({notes}) · [Download page](""" + PAGE + """)

{kind}

New values for `SQLITE_VERSION`:

```
SQLITE_YEAR={year}
SQLITE_NUM={num}
SQLITE_SHA3={sha3}
```

The steps are in `docs/interface.md`, "Updating for a new SQLite".
"""


def fail(msg):
    sys.exit("check-sqlite: " + msg)


def parts(num):
    """3550100 -> (3, 55, 1)"""
    return num // 1000000, num // 10000 % 100, num // 100 % 100


def dotted(num):
    return "%d.%d.%d" % parts(num)


def pinned():
    """The number and hash in SQLITE_VERSION."""
    with open(os.path.join(ROOT, "SQLITE_VERSION")) as f:
        text = f.read()
    num = re.search(r"^SQLITE_NUM=(\d{7})$", text, re.M)
    sha3 = re.search(r"^SQLITE_SHA3=([0-9a-f]{64})$", text, re.M)
    return (int(num.group(1)), sha3.group(1)) if num and sha3 else fail("cannot read SQLITE_VERSION")


def published(page):
    """The amalgamations on the page: a list of (number, year, hash)."""
    found = []
    for line in page.splitlines():
        if line.startswith("PRODUCT,") and "/sqlite-amalgamation-" in line:
            m = PRODUCT.fullmatch(line.strip())
            if not m or parts(int(m.group(5))) != tuple(map(int, m.group(1, 2, 3))):
                fail("cannot read this line of the download page: " + line)
            found.append((int(m.group(5)), m.group(4), m.group(6)))
    return found if found else fail("the download page lists no amalgamation")


def download():
    for wait in (10, 60, None):
        try:
            with urllib.request.urlopen(PAGE, timeout=60) as r:
                return r.read().decode("utf-8")
        except (OSError, http.client.HTTPException) as e:
            if wait is None:
                fail("cannot download %s: %s" % (PAGE, e))
            time.sleep(wait)


def gh(*args):
    return subprocess.run(("gh",) + args, check=True, stdout=subprocess.PIPE, universal_newlines=True).stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--page")
    ap.add_argument("--create", action="store_true")
    a = ap.parse_args()

    if a.page:
        with open(a.page, encoding="utf-8") as f:
            page = f.read()
    else:
        page = download()
    ours, our_sha3 = pinned()
    found = published(page)
    for num, year, sha3 in found:
        if num == ours and sha3 != our_sha3:
            fail("SQLite %s has another hash on the download page than in SQLITE_VERSION: %s" % (dotted(num), sha3))
    num, year, sha3 = max(found)
    if num <= ours:
        print("SQLite %s is the newest (sqlite.org has %s)" % (dotted(ours), dotted(num)))
        return

    kind = NEW_PATCH if parts(num)[:2] == parts(ours)[:2] else NEW_MINOR
    title = "Update to SQLite " + dotted(num)
    body = BODY.format(version=dotted(num), ours=dotted(ours), year=year, num=num, sha3=sha3,
                       notes="https://sqlite.org/releaselog/%d_%d_%d.html" % parts(num),
                       kind=kind.format(minor=parts(num)[1]))
    if not a.create:
        print(title + "\n\n" + body)
        return
    issues = json.loads(gh("issue", "list", "--state", "all", "--limit", "10000", "--json", "title,url,state"))
    for i in issues:
        if i["title"] == title:
            print("there is an issue for SQLite %s: %s" % (dotted(num), i["url"]))
            return
    for i in issues:
        if i["state"] == "OPEN" and re.fullmatch(r"Update to SQLite [\d.]+", i["title"]):
            body += "\nThis replaces " + i["url"] + "\n"
    print(gh("issue", "create", "--title", title, "--body", body, "--label", "enhancement").strip())


if __name__ == "__main__":
    main()
