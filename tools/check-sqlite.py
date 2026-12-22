#!/usr/bin/env python3
"""check-sqlite.py - is there a newer SQLite than the one in SQLITE_VERSION?

Reads the product list that sqlite.org's download page has for scripts. If its
amalgamation is newer than ours, prints the title and text of an issue about it,
with the new values for SQLITE_VERSION. With --create, opens that issue with gh,
unless there is one with the same title, open or closed.

It fails if the page has no such list or an amalgamation line it cannot read, so
that a change to the page does not look like "nothing new".

Usage: check-sqlite.py [--page FILE] [--create]
  --page FILE   read a saved page instead of sqlite.org's
"""
import argparse
import json
import os
import re
import subprocess
import sys
import urllib.request

PAGE = "https://sqlite.org/download.html"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# PRODUCT,VERSION,RELATIVE-URL,SIZE-IN-BYTES,SHA3-HASH, and perhaps more columns one day
PRODUCT = re.compile(r"PRODUCT,(\d+)\.(\d+)\.(\d+),(\d{4})/sqlite-amalgamation-(\d{7})\.zip,\d+,([0-9a-f]{64})(?:,.*)?")

NEW_MINOR = """\
This is a new minor version, so the library becomes {minor}.0:

- [ ] `src/version.h`: `LIB_VERSION` {minor}, `LIB_REVISION` 0, and `LIB_DATE`
- [ ] New functions can be added: `make gen` lists them"""

NEW_PATCH = """\
This is a patch release of the minor version we have, so the library stays at version {minor}:

- [ ] `src/version.h`: one more in `LIB_REVISION`, and `LIB_DATE`
- [ ] No new functions: if `make gen` lists any, they go in `interface/excluded.txt` until the next minor version"""

BODY = """\
SQLite {version} has been released. We have {ours}.

[Release notes]({notes}) · [Download page](""" + PAGE + """)

New values for `SQLITE_VERSION`:

```
SQLITE_YEAR={year}
SQLITE_NUM={num}
SQLITE_SHA3={sha3}
```

{kind}
- [ ] The versions in `README.md` and the release files
- [ ] The tests, then `make -f Makefile.amiga test-dist`

"Updating for a new SQLite" in `docs/interface.md` has the details.
"""


def fail(msg):
    sys.exit("check-sqlite: " + msg)


def parts(num):
    """3550100 -> (3, 55, 1)"""
    return num // 1000000, num // 10000 % 100, num // 100 % 100


def dotted(num):
    return "%d.%d.%d" % parts(num)


def pinned():
    with open(os.path.join(ROOT, "SQLITE_VERSION")) as f:
        m = re.search(r"^SQLITE_NUM=(\d{7})$", f.read(), re.M)
    return int(m.group(1)) if m else fail("no SQLITE_NUM in SQLITE_VERSION")


def published(page):
    """The newest amalgamation on the page: (number, year, hash)."""
    found = []
    for line in page.splitlines():
        if line.startswith("PRODUCT,") and "/sqlite-amalgamation-" in line:
            m = PRODUCT.fullmatch(line.strip())
            if not m or parts(int(m.group(5))) != tuple(map(int, m.group(1, 2, 3))):
                fail("cannot read this line of the download page: " + line)
            found.append((int(m.group(5)), m.group(4), m.group(6)))
    return max(found) if found else fail("the download page lists no amalgamation")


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
        with urllib.request.urlopen(PAGE, timeout=60) as r:
            page = r.read().decode("utf-8")
    ours = pinned()
    num, year, sha3 = published(page)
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
    issues = json.loads(gh("issue", "list", "--state", "all", "--limit", "10000", "--json", "title,url"))
    for i in issues:
        if i["title"] == title:
            print("there is an issue for SQLite %s: %s" % (dotted(num), i["url"]))
            return
    print(gh("issue", "create", "--title", title, "--body", body, "--label", "enhancement").strip())


if __name__ == "__main__":
    main()
