# Locking and file access

How the library lets several connections, in one program or many, share SQLite databases while
keeping every other program out. Code: `src/amivfs.c` (policy), `src/lockmgr.c` (lock states),
`src/os_dos.c` (AmigaDOS). Measurements behind it: `research/findings.md`, "File system behaviour".

## The problem

SQLite wants, per connection, the five lock states of its rollback journal: NONE, SHARED, RESERVED,
PENDING, EXCLUSIVE. Many readers, one writer, a writer that waits for readers to finish without
being starved. On Unix these are byte-range locks the kernel keeps per process.

AmigaDOS offers whole-file locks only: shared or exclusive, held per lock or per open handle. That
is enough to keep other programs out, and nothing like enough to tell connections apart. Two
connections in one program that each tried to hold a file exclusively through DOS would refuse each
other. Record locks exist on RAM: and FFS only, not on PFS3 or SFS.

So the split is:

- **Inside the library**, SQLite's lock states are bookkeeping in memory (`lockmgr`). Every client
  goes through one copy of the library, so one table sees everyone.
- **Outside the library**, AmigaDOS keeps other software away: the library holds each file with one
  exclusive DOS lock for as long as any connection has it open.

## One handle per file

Every distinct file is opened once, however many connections use it (`Entry` in `amivfs.c`), and the
connections share that handle. This follows from the exclusive hold: a second `Open` or `Lock` of
the same file by the library itself would be refused like anyone else's.

Consequences, all deliberate:

- **File identity** cannot be tested on the file. Two names are the same file if their containing
  directories are the same (`SameLock` on shared directory locks, which sees through assigns and
  relative paths) and the leaf names match without regard to case. (`os_ident_*`)
- **The size is cached.** The library is the only writer, so it knows the size and need not ask the
  file system for it on every write.
- **Each file has one file position**, so reads and writes on an entry take turns (`Entry.io`). Reads
  skip the `Seek` when already in the right place.
- **Journals and temporary files go through the same table**, so a connection can read another's
  journal when SQLite checks for a hot one (it does, in the persistent journal modes).
- **A file opened read-only first and read-write later** is upgraded in place by closing the shared
  hold and taking an exclusive one (`os_reopen_rw`). For an instant the file is unheld; if another
  program takes it then, the open reports busy.

## The exclusive hold

`Lock(EXCLUSIVE_LOCK)` followed by `OpenFromLock()`. Measured on RAM:, FFS (floppy and hard disk),
PFS3 and SFS under Kickstart 3.1: on all of them this refuses every other open, lock, delete and
rename of the file (`ERROR_OBJECT_IN_USE`). `Open(MODE_READWRITE)` is not used: it takes a shared
lock on four of the five and an exclusive one on PFS3.

Read-only opens take a shared lock instead, so a read-only database can be shared with other
programs reading it.

If the file is held by someone else, `xOpen` returns `SQLITE_BUSY`. SQLite passes that back from
`sqlite3_open_v2` unchanged (measured). No busy handler exists yet at that point, so the library
does not wait; the caller decides whether to retry.

Not supported: **network file systems** (Envoy, SMB mounts). Gutmann found Envoy does not enforce
exclusive holds, and they are untested here. Using a database over a network is safe only from one
machine at a time.

## Lock states (`lockmgr`)

Pure logic, no operating system calls, called with one mutex held. The rules are those SQLite's own
Unix VFS gets from byte-range locks, and a test checks that: `test/lockmgr_test.c` runs six million
random operations on 2, 3 and 5 connections against an independent model in which each connection
is a separate process holding POSIX-style range locks on the PENDING byte, the RESERVED byte and the
SHARED range, following `os_unix.c`. Both must agree on every result and every level.

- SHARED: refused while another connection holds PENDING or EXCLUSIVE (a writer is waiting for
  readers to drain, so no new ones).
- RESERVED: one connection at a time, alongside readers. Not refused by a waiting PENDING holder
  (the model caught this: an earlier version refused it, which SQLite's Unix VFS does not).
- EXCLUSIVE: taken through PENDING. If other readers remain, the request returns busy and leaves the
  connection at PENDING, so the readers drain and SQLite retries. A connection may go from SHARED
  straight to EXCLUSIVE (hot journal recovery).
- Unlocking to SHARED or NONE releases everything above.
- `xCheckReservedLock` is true if any connection holds RESERVED or more. It must be accurate, or a
  journal left by a crash is never rolled back.

## Making files bigger

`Seek()` past the end of a file fails on every file system tested, and PFS3 does not zero space it
gives a growing file. SQLite expects the gap to read as zeros. So the VFS writes the zeros itself
before any write beyond the end, and for `xTruncate` to a larger size (`fill_zeros`). The in-guest
test dirties the disk first, so a file system that left it to chance would fail.

The largest file is 2 GB − 1: dos.library 3.x has no 64-bit file calls. Writing past it returns
`SQLITE_FULL` before touching the disk.

## Clients that disappear

AmigaOS has no resource tracking: a killed program closes nothing, and a library is never told an
opener has gone. The library owns the DOS handles, so a dead client cannot leave a *file* locked. What
it can leave is its entries in the lock table, with a journal on disk.

The recovery is designed in, not yet complete. When a lock request fails with busy,
`amiLock` calls a registered hook (`amivfs_set_reaper`) with no library locks held, then tries once
more. The hook's job (Phase 2, library packaging) is to find clients whose task no longer exists and
close their connections: an ordinary `sqlite3_close()` rolls back an open transaction and releases
every lock through the normal path. Tested with a stand-in hook that closes a connection in the
middle of a write transaction (`test_dead_client`).

Not covered: a client killed while *inside* a library call that holds a library-wide mutex. The
window is small (the table mutex is held only for bookkeeping), and it is the same exposure every
shared library using semaphores has.

## Sync

`os_sync` sends `ACTION_FLUSH` to the file system (`dos.library`'s `Flush()` only empties the
handle's buffer). All five file systems accept it. On FFS before V43 (Kickstart 3.1) the packet
returns before the data is written, so there it is an ordering point, not a guarantee. The reply is also
not reliable there: FFS 3.1 never sets the result, so it comes back as junk, including zero. The result is
therefore looked at only on dos.library 43 and later, where a refusal is an I/O error (except "packet not
known"); before that it is ignored. (A code review suggested checking it everywhere; that broke every
commit on FFS under 3.1, so it was not kept.)

## Known limits

- **Opening a file holds the library-wide table mutex across the DOS calls** (`Lock`, `Examine`,
  `OpenFromLock`, and `SameLock` while looking for the file in the table). While one task opens a database
  on a slow device (a floppy spinning up, a network handler), other tasks' lock, unlock and close calls
  wait behind it, including calls for unrelated databases. Correct, but not as concurrent as it could be.
  The fix is an "opening" state on the entry so the mutex can be dropped around the DOS work; planned
  for Phase 2, when several programs really do share the library. (Found by code review.)
- **DOS requesters for a path the caller named.** Looking up the directory of a database path can put up
  "Please insert volume X" if the volume is absent. That is deliberate: it is the standard AmigaDOS
  behaviour for a path the caller chose, and it lets a user insert the disk. Anything the library
  chooses for itself (temporary files) is probed with requesters off. A caller that must never be
  asked, such as an ARexx host running unattended, sets its own `pr_WindowPtr` to -1 before calling,
  as for any DOS call.
- **A client killed inside a library call** (see "Clients that disappear").

## Where it is tested

| What | Where |
|---|---|
| Lock rules against an independent model | `test/lockmgr_test.c` (host) |
| VFS with real SQLite: sharing, busy, outsider, identity, zero-fill, hot journal, killed client, read-only, temporary files, threads | `test/vfs_test.c` (host; also under ThreadSanitizer and AddressSanitizer: `make test-tsan test-asan`) |
| The same on AmigaDOS, with real locks and real processes | `test/amiga_test.c`, run on RAM:, FFS, PFS3 and SFS by `tools/test-on-amigaos.sh` |
| Whether a file system enforces what this relies on | `research/phase0/fs-matrix.sh` |

volamos enforces no locks (its volumes are host directories), so the outsider test is meaningful
only on real AmigaOS.
