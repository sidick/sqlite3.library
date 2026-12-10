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
- **Opening, upgrading and closing a file are done outside the table's mutex.** They are DOS calls
  (`Lock`, `Examine`, `OpenFromLock`, `Close`) that can take seconds on a slow device: a floppy
  spinning up, a network handler. Meanwhile the file's entry stays in the table marked busy. Lock and
  unlock calls, and opens of other files, go on. An open, delete or access check of the *same* name
  waits for the work to finish, then looks again (`wait_for`). So an open that comes during a close
  finds the file closed, not still held and busy, and two tasks opening one file at once share one
  handle. The waiter sleeps a tick (1/50 s) at a time, so it wakes at most a tick after the work is
  done, once it is scheduled. `amivfs_close_all()` does not wait
  for a busy entry: it takes it out of the table, and the worker releases the file when it is done.
  At expunge no live client is inside a call, so a task still working is a dead one, which would
  never finish; its file stays open (see "A client killed inside a library call").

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
opener has gone. The library owns the DOS handles, so a dead client cannot leave a *file* locked, unless
it was killed inside a library call (Known limits). What it can leave is its entries in the lock table,
with a journal on disk.

`sqlite3.library` finds dead clients by looking. Each `OpenLibrary()` gets its own base (`src/lib_main.c`),
recording the task that opened it and the connections it made (`src/lib_track.c`). Two things make the
library look: every `Open`, and any lock request that is refused as busy (`amiLock` calls a hook with no
library lock held, then tries once more). For each opener whose task has gone, the library abandons the
connections it left (below) and drops its base.

**Abandoned, not closed.** Closing a connection calls into the client: the `xDestroy` of a function,
collation or module it registered, the destructor of a value it bound to a statement it left unfinalized,
a virtual table's `xDisconnect`. A dead client's code has been unloaded, so on real Kickstart 3.1 that
crashed the next program to use the library (`test/lib_dead.c` leaves such destructors behind; with the
old close, the program after it failed with an address error). So the reaper does not close a dead
client's connections or finalize its statements, and none of its code is called (`abandon` in
`src/lib_track.c`):

1. Its database and journal files are released underneath SQLite (`amivfs_abandon`): its locks are
   dropped and the library's hold on the files let go, as a close would.
2. A write it left open is not rolled back by it. Its journal stays on disk. Once every dead opener found
   in that pass has been dealt with, the reaper opens each such database with a connection of its own
   (`amilib_recover`), so SQLite rolls the journal back as it would after a crash, before the program that
   triggered the reaper goes on. If another program has already rolled the journal back, there is
   nothing to do. If recovery fails for a reason that may pass (busy, out of memory, an I/O error, or a
   file that cannot be opened, as when the disk is out of its drive), it is tried again at later
   `OpenLibrary` calls, 20 attempts in all; after that it is recovered as usual by the next program that
   opens the database for writing.
3. The clean pages in the connection's cache are freed. The rest of the connection, and whatever the
   client's destructors would have freed, stay allocated: the connection until the library is expunged,
   the client's memory until the machine is reset, as for anything else a killed Amiga program leaves. A
   virtual table that held its own file open leaves that open.

Two exceptions, where nothing on disk can undo the write:

- `journal_mode=MEMORY` (or an in-memory `memdb` database): the undo record is in RAM, and pages may
  already have reached the file. Such a connection is rolled back in memory first. That runs the client's
  code if one of its own virtual tables took part in the write (`xRollback`), or if the write changed the
  schema while one of its virtual tables was in use (resetting the schema calls `xDisconnect`).
- `journal_mode=OFF`: there is no undo record. Nothing is rolled back; the file is left as SQLite leaves
  it after a crash under `OFF`, possibly half-written.

A program that calls `CloseLibrary` with connections still open is alive, its code loaded: those close
through the ordinary path, statements finalized and `sqlite3_close_v2()` rolling back.

Whether a task has gone cannot be told from its address: AmigaOS hands a dead task's address to the next
one at once (a process started a moment later, as `System()` does for each command, often gets it). So at `Open` the library puts a small
`MemList` on the opener's `tc_MemEntry` list. exec frees that list when the task is removed, so the node
is on the task's list exactly while it is the same task. Tested on real Kickstart 3.1:
`test/lib_dead.c` leaves a write transaction open and exits, and the next program finds the database
free and the write rolled back. (Before the token, it did not: the next process was at the same address.)

The check that the task is still there walks exec's ready and waiting lists under `Disable`, not just
`Forbid`: an interrupt's `Signal` moves a waiting task to the ready list, and a walk that had already passed
the ready list would then find a live task on neither and close its connections under it.
`test/lib_multi.c` found that: several programs write to one database through the library at once, while
another begins a write and exits without closing anything. All the writes must arrive, none of the dead
one's, and the file must pass `integrity_check` (`tools/test-lib-on-amigaos.sh`, on Kickstart 3.1).

Before closing or abandoning a connection, the library clears its hooks (trace, commit, rollback, update,
progress, busy, authorizer, collation-needed): a rollback, in memory or by closing, would call the rollback
hook.

Not covered:

- A dead client's own virtual table, under `journal_mode=MEMORY`: the rollback in memory can call it
  (above).
- A dead client's write under `journal_mode=OFF` is not undone (above).
- A program run from a Shell that exits *without* `CloseLibrary` (it forgot, or its exit handler did not run).
  A Shell runs the command in its own process, so the task and the token are still there, and the opener
  looks alive until that Shell ends. This is the ordinary AmigaOS rule that a program closes what it
  opens; the reaper is for processes that are killed or crash, and for programs started in a process of
  their own (`Run`, `System()`, Workbench, a task). Detecting the Shell case would need the command's own
  identity (`cli_Module`), which is not done.
- An opener base used by tasks other than the one that opened it: its liveness is the opening task's, so
  if that task goes the library closes its connections while the others may still be using them. Each
  task should `OpenLibrary()` for itself.
- A client killed while *inside* a library call that holds a library-wide mutex. The window is small (the
  table mutex is held only for bookkeeping), and it is the same exposure every shared library using
  semaphores has.
- `sqlite3_close_v2()` with statements still open, followed by the client dying: SQLite keeps the
  connection as a "zombie" until the last statement is finalized, and the library no longer tracks it, so
  its locks stay. A client that uses `close_v2` that way should finalize before it exits. (A dead client's
  blob handles and backups are no longer a problem: its connections are abandoned, not closed.)
- Memory a client allocated with `sqlite3_malloc()` and never freed stays allocated until the library is
  expunged.

## Sync

`os_sync` sends `ACTION_FLUSH` to the file system (`dos.library`'s `Flush()` only empties the handle's
buffer). All five file systems accept it. On FFS before V43 (Kickstart 3.1) the packet returns before
the data is written, so there it is an ordering point, not a guarantee. The reply is also not reliable
there: FFS 3.1 never sets the result, so it comes back as junk, including zero. The result is therefore
ignored for FFS before V43, and for every other file system a refusal is an I/O error (except "packet
not known"). On dos.library 40 the file system is told by its disk type (`ACTION_DISK_INFO`, asked at a
file's first sync): `DOS\0` to `DOS\7` is FFS, and a handler that does not know the packet is not
believed either. No answer otherwise, no disk, or an unreadable or non-DOS one says nothing yet: the
reply is not believed this time and the question is asked again at the next sync. An FFS 43 or later
loaded from disk on a 3.1 ROM is still treated as FFS 40, its replies ignored, which is the safe side.
The question costs one packet per file once answered (the journal is a new file in every transaction),
one per sync while it is not, and one per journal deletion under `synchronous=EXTRA`; a commit makes
dozens of writes and flushes. PFS3 and SFS reply properly when all is well, but not always when the disk
fails under them; see `docs/durability.md`, which also covers the journal's deletion being flushed under
`synchronous=EXTRA` (`os_sync_dir`).

## Known limits

- **A path that names a device (`DF0:db.sqlite`) follows whatever disk is in the drive.** If the disk
  is changed while a database is open, the journal, and the flush of its deletion, go to the new
  disk. Name the volume (`MyDisk:db.sqlite`) for removable media: a changed disk then makes DOS ask
  for the right one, or the operation fail.

- **Looking a name up in the table calls `SameLock` under the table's mutex**, for each open file with
  the same leaf name. Opening, upgrading and closing are outside it (see "One handle per file"), but
  this comparison is not. When both directories are on one volume, `SameLock` asks that file system
  (`ACTION_SAME_LOCK`), and waits if the file system is busy, with the table's mutex held. That happens
  only when an open file has the same leaf name on the same volume: most often the same database opened
  a second time.
- **DOS requesters for a path the caller named.** Looking up the directory of a database path can put up
  "Please insert volume X" if the volume is absent. That is deliberate: it is the standard AmigaDOS
  behaviour for a path the caller chose, and it lets a user insert the disk. Anything the library
  chooses for itself (temporary files) is probed with requesters off. A caller that must never be
  asked, such as an ARexx host running unattended, sets its own `pr_WindowPtr` to -1 before calling,
  as for any DOS call.
- **A client killed inside a library call** (see "Clients that disappear"). Killed while opening,
  upgrading or closing a file, it leaves that file's entry busy: later opens, deletes and access checks
  of the same name wait for good. Killed while upgrading, it also holds the file's I/O mutex, so the
  connections already on the file wait for good at their next read or write. At the DOS level the file
  is then left as the killed call left it: still open, closed, or held by a bare `Lock` nothing will
  release. Other files are not affected.
- **The table's mutex is an exec semaphore**, which hands itself to the next task waiting for it whether
  or not that task gets to run. Under contention, every task can wait behind a low-priority one until it
  is scheduled. That is true of any semaphore shared by tasks of different priority.

## Where it is tested

| What | Where |
|---|---|
| Lock rules against an independent model | `test/lockmgr_test.c` (host) |
| VFS with real SQLite: sharing, busy, outsider, identity, zero-fill, hot journal, killed client, read-only, temporary files, slow opens and closes, threads | `test/vfs_test.c` (host; also under ThreadSanitizer and AddressSanitizer: `make test-tsan test-asan`) |
| The same on AmigaDOS, with real locks and real processes | `test/amiga_test.c`, run on RAM:, FFS, PFS3 and SFS by `tools/test-on-amigaos.sh` |
| Whether a file system enforces what this relies on | `research/phase0/fs-matrix.sh` |

volamos enforces no locks (its volumes are host directories), so the outsider test is meaningful
only on real AmigaOS.
