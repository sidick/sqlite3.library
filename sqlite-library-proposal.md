# Proposal: sqlite3.library, SQLite as an AmigaOS Shared Library, with Clients

**Status:** Candidate (Dec 2026), revised 2026-12-09 after Phase 0 research. Initial target AmigaOS 3.x on 68k (68020 or better)
**Feasibility estimate:** High (~80%) for the library with SQLite's default rollback journal and the shell as first client. Phase 0 has removed the largest unknowns: current SQLite builds unmodified and gives host-identical results. Write-ahead logging stays a later option (~50%)
**Dependencies:** SQLite amalgamation (public domain, current 3.55 series); AmigaPorts `m68k-amigaos-gcc` 16.2, installed at `/opt/m68k-amigaos-gcc-16.2` (rc27, with vbcc and sfdc); Steffen Gutmann's SQLite 3.34.0 Amiga port as prior art (its `os_amiga.c` is public domain); volamos and Copperline for testing; fstest for crash tests; the sqllogictest runner and corpus; the MicroPython Amiga port as a client
**Evidence:** `research/findings.md` holds the measurements and sources behind this revision; `research/phase0/` holds the probe scripts; `research/proposal.md` is the proposal as first written

## Summary

Build current SQLite as `sqlite3.library`, one shared copy for every
program on the machine, with a header that keeps the standard SQLite C
API so existing code compiles against it unchanged. Ship clients with it:
the `sqlite3` shell, a link-library stub for ported software, a
MicroPython `sqlite3` module and an ARexx host.

A shared library is worth more here than the usual disk and memory
saving. Because every client goes through one piece of code in one
address space, the library can do things a statically linked SQLite on
the Amiga cannot: lock databases between connections and programs in
memory, and possibly support write-ahead logging. No 68k shared library
of SQLite exists, and nothing on 68k is newer than 3.34.

## What Phase 0 changed

The first draft was written before anything had been built or the
existing port inspected. The research changed these points; each is
taken up in its section below.

- **It builds and works.** The unmodified 3.55.0 amalgamation compiles
  with GCC 16.2 with no warnings and no source changes, and a smoke test
  under volamos gives output byte-identical to host SQLite 3.55.0, with
  and without FPU code. Code size is about 540 KB.
- **The 32-bit-only build is dropped.** It saves 6% and upstream does
  not support it.
- **Locking in 1.0 is done in the library, not left to AmigaDOS alone.**
  A DOS exclusive hold would refuse a second connection from the *same*
  program, which is a common pattern, and DOS cannot give the
  per-connection shared, reserved and exclusive states SQLite expects.
  The in-memory lock table, previously kept in reserve, moves into
  Phase 1. Sharing between programs then comes with it. This is the one
  design decision in this revision, agreed 2026-12-09; see The Amiga VFS.
  (An early worry, that a refused open would surface as "cannot open"
  and not "busy", turned out not to apply: SQLite passes `SQLITE_BUSY`
  from `xOpen` through.)
- **File system behaviour was measured on real AmigaOS**, not read from
  documentation: the exclusive hold works on RAM:, FFS, PFS3 and SFS;
  `SetFileSize()` works on all of them; PFS3 does not zero a grown file
  and `Seek()` past the end fails everywhere, so the VFS fills gaps with
  zeros itself.
- **Per-opener data copies are the wrong library model.** The standard
  per-opener templates copy the whole data segment; SQLite's global state
  must be a single copy.
- **Files stop at 2 GB.** OS 3.x has no 64-bit file calls at all.
- **Gutmann's OS layer is public domain** and his port is a static
  library, built without thread safety.
- **MorphOS has a shared `sqlite.library`** (SQLite 3.7.16.2). Its
  calling convention is PowerPC-native, so there is nothing to match, but
  its naming for varargs entry points is worth copying.

## Prior art

- **SQLite 3.34.0 for Amiga** (Steffen Gutmann, Aminet
  `biz/dbase/sqlite-3.34.0.a-amiga.lha`, readme dated January 2021,
  rebuilt and re-uploaded 2025): 68k AmigaOS 3.0+, OS4, MorphOS, AROS;
  built with gcc 3.4, no ixemul. Inspected:
  - A **static** `libsqlite3.a` (807 KB) and the `sqlite3` shell
    (787 KB), built `THREADSAFE=0` at `-O2`. No shared library.
  - `src/os_amiga.c` (2,535 lines) carries SQLite's own "The author
    disclaims copyright" header, so it is public domain. The readme
    states no licence.
  - `amiga-diff.txt`: changes to core SQLite files are almost all
    workarounds for gcc 3.4.0 bugs. None is needed with GCC 16.2.
  - Locking: where the file system supports `LockRecord()` it uses that;
    otherwise three lock files (`.slock`, `.rlock`, `.plock`) held open
    and tested with `DeleteFile()`. A plain dot-lock style also exists.
  - Stated limits: no write-ahead logging, no loadable extensions, 2 GB
    files, VACUUM by rewriting the file where the file system cannot
    truncate.
  - He ran SQLite's own Tcl test suite on 68k using an ixemul port of
    Tcl 8.6.10 (500 KB stack); the 9 MB result log is in the archive.
  - His notes on DOS behaviour are a list of things to re-test: record
    locking failed for him on FFS and worked on RAM:; `SetFileSize()`
    failed on OFS and FFS; locking with `Lock()` failed over Envoy, where
    a read-write open succeeded on a file held by another opener.
- **Users of that port:** BeeBase (Gutmann's own database, which needs
  multi-instance and network locking) and Odyssey on OS4. An OS4 rebuild
  is on os4depot (2025), also static.
- **MorphOS `sqlite.library`:** a real Exec library shipped with the OS,
  190 functions, SQLite 3.7.16.2 as of 2015-era data. Values of 64 bits
  and doubles are passed by value in the PowerPC convention. Varargs
  functions are exported in `va_list` form (`sqlite3_vconfig`,
  `sqlite3_db_vconfig`, `sqlite3_vlog` and so on). The MorphOS SDK also
  has a static library reported as 3.38.0.
- **Hollywood plugin** (2017): embeds SQLite 3.6.1 on every platform.
  SQLMan (updated 2025) is a Hollywood program and uses SQLite through
  it, not through Gutmann's port.
- **Older ports:** SQLite 2.0.3 (Geek Gadgets, 2001), 3.2 for MorphOS and
  3.3 for OS4 (2006), 3.2.2 in AROS contrib as a program.
- **AmiDB** (GitHub): a separate SQLite-like engine for 68000 machines,
  not SQLite. Different goal.
- No ARexx host for SQLite was found on any Amiga platform.

## Design

### Build and upstream tracking

- The amalgamation is compiled unmodified with `SQLITE_OS_OTHER=1`, which
  removes the Unix and Windows layers. Everything Amiga-specific lives in
  separate files using SQLite's official extension points: a VFS, a mutex
  implementation, and memory methods. Moving to a new SQLite release is
  then a matter of dropping in the new amalgamation and re-running the
  tests. Phase 0 confirmed this works for 3.55.0.
- Default build `-Os -m68020-60 -msoft-float`, so one library serves
  machines with and without an FPU. Measured with GCC 16.2 rc27:

  | Build | Code size |
  |---|---|
  | Default options, thread-safe, `-Os` | 569 KB |
  | Size-trimmed options, `-Os` | 539 KB |
  | The same at `-O2` (default options) | 857 KB |
  | Trimmed, JSON removed | 509 KB |
  | Trimmed, FTS5 added | 656 KB |
  | Trimmed, R-Tree added | 562 KB |
  | Trimmed, FPU code (`-m68881`) | 537 KB |

  Data and BSS together are under 7 KB.
- **One library file: soft float, `-Os`.** Measured with SQLite's
  `speedtest1` under volamos's cycle-timed mode (see
  `research/findings.md` for the table and its limits):
  - FPU code is within 1% on general work and 5 to 9% faster on the
    floating-point test set, its best case. SQLite converts between text
    and floating point with integer arithmetic, which is where that test
    spends its time. An FPU-tuned second file is not worth shipping.
  - `-O2` is 5 to 10% faster on general and JSON work and about 20%
    faster on floating-point work, for 290 KB more code (half as large
    again) and 8% more stack. Not worth it.
- **The library carries its own soft-float routines.** The toolchain's
  double-arithmetic helpers are not self-contained: they are libnix
  routines that call `mathieeedoubbas.library`. The library supplies its
  own instead (add, subtract, multiply, divide, compare, and conversions
  to and from 32- and 64-bit integers and single precision: about twenty
  small functions), so it depends on no system library beyond exec, dos
  and timer. A fitted FPU gained a soft-float build only about 1% through
  the system library, so nothing is lost. The routines are checked
  against the host as part of the differential tests.
- The library is built without C startup code. Measured, the amalgamation
  needs only: twelve memory and string functions (`memcpy`, `memset`,
  `memcmp`, `memmove`, `memchr`, `strlen`, `strcmp`, `strncmp`, `strchr`,
  `strrchr`, `strspn`, `strcspn`); libgcc's 64-bit integer and double
  helpers; `malloc`, `free` and `realloc`, which go away with
  `SQLITE_ZERO_MALLOC` and our own memory methods; and `localtime`, which
  is supplied from locale.library or removed with `SQLITE_OMIT_LOCALTIME`.
  No stdio, no math library, no errno. There is no per-process C library
  state to worry about.
- Requires `<stdint.h>` with `UINT64_C` and a C99 compiler, which GCC
  16.2 provides.
- Compile-time options: JSON kept (30 KB); loadable extensions off;
  shared cache off; memory-mapped I/O off; byte order set explicitly;
  recursion limits lowered (see Stack). Suggested default for the other
  two: R-Tree off (23 KB) and FTS5 off (117 KB) until someone asks, since
  either can be switched on later without changing the interface. To be
  confirmed.

### Staying current with upstream

Following a new SQLite release should be a routine, mostly automatic job.
The rules that make it so:

- **No patches to SQLite's source.** The amalgamation is used exactly as
  published. Compile options live in one configuration header that the
  amalgamation is told to include. If a patch ever becomes unavoidable it
  is a small patch file applied by the build script, with a written
  reason and the aim of removing it or getting the fix accepted upstream.
- **The library interface is generated, not hand-written.** A script
  reads upstream's `sqlite3.h` and produces the SFD, the inline wrappers
  and the stub library, using a short table of rules for the awkward
  cases (64-bit values, doubles, varargs, callbacks). A function added
  upstream appears in the Amiga library on the next build; one the rules
  cannot handle stops the build with a message instead of being silently
  left out.
- **Library entry points are only ever appended.** The generator keeps a
  committed list of existing entries and their order, so a program built
  against an older library keeps working with a newer one. Functions
  upstream deprecates stay in place.
- **Version numbers follow SQLite's.** The library's version and revision
  are taken from the SQLite release (3.55.0 gives version 55, revision 0),
  with the project's own build number in the version string, so a client
  can ask for "at least SQLite 3.50" in `OpenLibrary()`.
- **An update job in CI.** On a schedule it checks for a new upstream
  release (the download page carries a machine-readable list with
  hashes), fetches the amalgamation, builds with the pinned compiler,
  runs the differential test corpus under volamos against host SQLite of
  the same version, and opens a pull request carrying the results, the
  list of interface changes and the change in library size. A person
  reviews and merges; the existing Aminet release action publishes.
- **Known differences are written down.** Tests that legitimately differ
  on the Amiga (path syntax, features switched off) are listed in a file
  with reasons, so a new failure stands out.
- **Size is tracked per release.** SQLite grows; when a release pushes
  the library past a set budget, the pull request says so and features
  are reviewed. The compiler matters too: three release candidates of
  GCC 16.2 gave sizes 3% apart.
- **Upstream point releases matter.** 3.54.1 fixed a heap overflow
  specific to 32-bit builds, so 3.54.0 must never be shipped.

### A 32-bit-only build: considered and dropped

The first draft proposed investigating a build whose internal 64-bit
type is 32 bits. Phase 0 answers it:

- The options (`SQLITE_INT64_TYPE`, `SQLITE_32BIT_ROWID`) come from a
  single 2006 change, are undocumented and are not tested upstream. The
  current source shifts by 32 and uses 64-bit constants throughout. The
  only field report found, from 2013, was of such a build returning no
  rows.
- It compiles (with 193 warnings) and saves 34 KB, 6% of the library.
- It could not read 8-byte integers or large row IDs in a database from
  another machine, and dates and file offsets also use the type.

A 6% saving does not justify an unsupported build with an incompatible
file format. The library is built with real 64-bit integers only.

### The library boundary

The rule: **library entry points take and return only 32-bit values and
pointers, and the header restores the standard API on top of them.**

- **64-bit integers.** Each 64-bit argument crosses as two 32-bit halves,
  and each 64-bit result comes back through a pointer. Inline functions
  in `sqlite3.h` split and join, so `sqlite3_bind_int64()`,
  `sqlite3_column_int64()` and the rest look exactly as upstream to GCC
  and vbcc clients. SAS/C, which has no 64-bit type, calls the pointer
  forms directly.
- **Doubles.** The same treatment: a double crosses as its two 32-bit
  halves or by pointer, never in an FPU register, so clients built with
  and without FPU code generation use the same library. This matters:
  both GCC and vbcc return doubles in FP0 when generating FPU code and in
  D0/D1 otherwise.
- **This is stricter than existing practice, deliberately.** AmiSSL
  passes doubles and 64-bit values as register pairs (`d0-d1`) and
  returns 64-bit results in D0/D1, which GCC and vbcc agree on but SAS/C
  needs macros for, and which sfdc's own documentation calls "probably
  broken" in places. Two halves in and a pointer out works identically
  from all three compilers.
- **Variable-argument calls** (`sqlite3_mprintf`, `sqlite3_snprintf`,
  `sqlite3_log`, `sqlite3_config`, `sqlite3_db_config`,
  `sqlite3_test_control`, `sqlite3_vtab_config`): the library exports
  argument-list forms, named as MorphOS names them (`sqlite3_vmprintf`,
  `sqlite3_vconfig`, `sqlite3_db_vconfig`, `sqlite3_vlog` and so on); the
  header provides the varargs spellings as wrappers.
- **Callbacks into client code** (the `sqlite3_exec` callback, custom SQL
  functions, collations, busy and progress handlers, authorisers): called
  with the standard C stack convention, as SQLite does internally and as
  AmiSSL documents for OS3. The documentation states what that requires
  of the client (a function built for stack arguments; `__saveds` or
  equivalent if the client uses a small-data model). No SQLite callback
  returns a double, so the FPU-dependent return convention never arises.
- **No structures by value.** GCC, vbcc and SAS/C each return small
  structures differently. The SQLite API has none; the generator rejects
  any that appear.
- **SFD-defined, and the SFD file ships** in the developer archive
  alongside the generated headers, so anyone can produce stubs, inlines
  and pragmas for their own compiler with sfdc or fd2pragma. OS4, MorphOS
  and AROS builds remain possible later. SAS/C pragmas allow at most 14 register arguments; no SQLite
  function comes near that.
- **Data exports** (`sqlite3_version[]`, `sqlite3_temp_directory`,
  `sqlite3_data_directory`) cannot be library entry points. The header
  maps the version string to the function form; the two directory
  variables are replaced by library settings.
- These choices are permanent once released, so Phase 2 includes a vbcc
  test client before anything ships. vbcc is in the same toolchain
  install. Its files are generated from the shipped SFD, so the test
  proves the SFD is usable by a compiler other than the one that built
  the library, which is the point of shipping it.

### Shared state

- **One data segment, shared by all openers.** The standard per-opener
  library templates (libnix `-ramiga-libr`, and AmiSSL's own startup)
  give each `OpenLibrary()` a private copy of the library's data. That is
  wrong here: SQLite's configuration, mutexes and the lock table must be
  one copy seen by every client. The library is a plain single-data
  library whose `Open` vector hands out a small base of its own making
  for each opener, carrying only that opener's list of connections. The
  toolchain's `examples/library` is the starting template.
- **Thread-safe build.** Many tasks call one copy of the code, so SQLite
  is built in its serialised mode (`SQLITE_THREADSAFE=1` with
  `SQLITE_MUTEX_NOOP=1`) and given a mutex implementation on exec
  semaphores through `sqlite3_config(SQLITE_CONFIG_MUTEX)` before it
  initialises. A `SignalSemaphore` is recursive, which covers both of
  SQLite's mutex kinds; its twelve static mutexes are twelve semaphores
  in the library's data.
- **Global configuration belongs to the library.** It configures SQLite
  once at start. SQLite already refuses almost every `sqlite3_config()`
  option after initialisation, so most of this needs no code. The library
  itself blocks the two that remain dangerous: the log callback (one
  global function pointer, which would point into a client that may
  exit) and `sqlite3_shutdown()`. Per-connection settings
  (`sqlite3_db_config`, `sqlite3_limit`, pragmas) work as normal.
- **Per-opener tracking.** The library records which connections belong
  to each opener. Connections and statements still open at
  `CloseLibrary()` are finalised and closed, so a program that exits
  untidily does not leave a database locked. Gutmann's port does the
  same at program exit for the same reason.
- **Memory.** SQLite is built with no allocator of its own and pointed at
  exec memory pools. The page cache default is small and set from prefs
  under `ENV:`, with a heap limit derived from free memory. Measured: a
  2,000-row table with one index peaked at 218 KB of heap.
- **Callers must be processes,** not bare tasks, since the library does
  DOS I/O on their behalf.
- **Stack.** Two measures:
  - SQLite's recursion is bounded by compile-time limits that default to
    workstation values: expression depth 1000, compound selects 500,
    trigger depth 1000. The library sets these low. The parser's own
    stack has grown on the heap since 3.46.
  - Entry points that can go deep check the caller's free stack and
    switch to a library-owned stack with exec `StackSwap()` when it is
    short, so clients are not required to raise their stack size. AmiSSL
    does exactly this. The compiler's stack-extension attribute is
    accepted but does nothing, so this is done by hand, with the switch
    written in assembly (GCC 16 has been seen to optimise away the stores
    such code depends on when it is written in C).

  Measured (pattern-fill probe, confirmed by volamos's stack report):
  ordinary statements, including vacuum, window functions, a 50-table
  join and recursive triggers 1,000 deep, need under 5 KB. Nesting is
  what costs, linearly: about 260 to 350 bytes per level of expression or
  view nesting, 510 bytes per `UNION ALL` term, 90 bytes per level of
  JSON. With SQLite's default limits that reaches about 350 KB.

  Settings (agreed 2026-12-09): expression depth 200, compound select 50,
  JSON depth 50, and a 128 KB library-owned stack, switched to when the
  caller has less than about 8 KB free. Measured at exactly these limits,
  the worst single construct (views nested 200 deep) peaks at 71 KB,
  nested function calls at about 66 KB and nested expressions at 55 KB,
  so 128 KB leaves about 1.8 times the worst. The levels of two constructs
  do add up: a contrived statement combining the two worst could need
  about 137 KB. Details and the per-construct table are in
  `docs/stack.md`. SQL beyond a limit gets SQLite's normal error.

  **The stack size is a setting** (`ENV:sqlite3/stack`, done in Phase 2),
  for programs whose callbacks need more than 128 KB. The default stays
  128 KB, which is also the least it takes.

  Two things found in Phase 1 bear on this:

  - **Callers really do start with a small stack.** A program started
    from the Shell gets 4 KB unless the user raised it, and
    `copperline --run` gives the same. Run that way the first
    test hung on real AmigaOS, corrupting memory, while under volamos
    (given 256 KB) it passed. So the stack switch is not an optimisation:
    without it the library fails for ordinary clients.
  - **A depth limit of 50 is too tight for real SQL, so it is 200.** Run
    through the sqllogictest corpus (machine-generated queries with long
    OR chains), stock SQLite passes everything and a build with the limit
    at 50 fails 12 of 26 scripts with "Expression tree is too large". At
    100, 2 fail; at 200, none (500 and 1000 also pass). The cost is the
    stack above.

### The Amiga VFS

Written fresh, with Gutmann's `os_amiga.c` as the map of known problems.
It is public domain, so parts can be taken directly if useful; any code
that is taken is credited in its file header. No approach to him is
needed.

- **Locking in 1.0: in the library, with AmigaDOS guarding the outside.**
  *This replaces the first draft's whole-file scheme.* That scheme had a
  connection hold the file exclusively through DOS for as long as it was
  open. Two things found in Phase 0 rule it out as it stood:
  - DOS cannot tell two connections in one program from two programs. A
    program opening a second connection to its own database, which is
    ordinary practice, would be refused.
  - A refusal by DOS happens when the file is opened, and SQLite reports
    a failed open as "unable to open database", not as busy. Busy
    handlers and timeouts would never run.

  So the library opens each database file once, however many connections
  use it, and keeps a table of open databases keyed by file identity
  (compared with `SameLock()`). The table holds SQLite's shared,
  reserved, pending and exclusive states for each connection, modelled
  on SQLite's own in-memory VFS (`memdb.c`), which does the same thing
  with counters. Connections share the one file handle under a
  semaphore. Several connections, in one program or several, then read
  and write one database with SQLite's normal rules and normal busy
  results.
- **Other software is kept out by DOS.** The library's one handle on a
  database is exclusive, taken with `Lock(EXCLUSIVE_LOCK)` and
  `OpenFromLock()`. (Opening with `MODE_READWRITE` would not do: it takes
  a shared lock on RAM:, FFS and SFS and an exclusive one on PFS3, so it
  cannot be relied on either way.) A statically linked SQLite, or any
  other program, cannot open, lock, delete or rename the file while the
  library has it, so nothing outside the library's lock table can touch
  it. Measured on real Kickstart 3.1 with RAM:, FFS (floppy and hard
  disk), PFS3 and SFS, all identical. No lock files, nothing to clean up
  after a crash.

  If the library cannot get the file because something else holds it,
  `xOpen` returns `SQLITE_BUSY` and `sqlite3_open_v2` passes it through
  to the caller unchanged (measured). No busy handler can exist at that
  point, so the library does any waiting itself: by default none, and a
  timeout set through the library's preferences if wanted.

  Read-only opens take a shared lock and `OpenFromLock()` on that, so
  read-only media work and several read-only programs can share a file.
  A shared hold cannot be upgraded later (`ChangeMode()` is unreliable),
  so a database opened read-only stays read-only.
- **Hot journals.** After a crash the journal is found by name and rolled
  back on the next open. The VFS must report journal existence
  accurately, and must answer "does another process hold a reserved
  lock" from the lock table alone.
- **A client killed mid-transaction.** AmigaOS has no resource tracking,
  and a library is never told that an opener has gone. A killed client
  cannot leave the *file* locked, because the library owns the DOS handle,
  but it can leave its SQLite lock state in the table, with a journal on
  disk. Each lock entry records its owning task; when a request has
  waited past its timeout the library checks that the owner still
  exists, and if not releases its locks, so the next connection rolls the
  journal back. To be designed and tested in Phase 1.
- **Later: write-ahead logging.** WAL needs memory shared between
  processes for its index, which on the Amiga can be memory owned by the
  library. With the lock table already in place this is a smaller step
  than before, but still a yes-or-no question for after release. The
  1.0 build omits WAL.
- **Statically linked SQLite** (Gutmann's port) uses record locks or lock
  files with ordinary shared opens. The library's exclusive hold keeps
  such programs out entirely while the library has a database open, and
  they keep the library out while they have it. The two never share a
  database, which is safe. Honouring his lock files so they could share
  is not planned.
- **Network file systems are not supported for shared use.** Gutmann
  found exclusive holds not enforced over Envoy. The documentation says
  so; a database on a network volume is safe only with one machine using
  it.
- **Truncation:** `SetFileSize()` shrinks the file. Measured working on
  RAM:, FFS, PFS3 and SFS under Kickstart 3.1, so Gutmann's "unsupported
  on FFS" does not hold there (his tests ran on host-directory mounts of
  an emulator). A handler that lacks it may report success wrongly, so
  the result is checked through `IoErr()`; rewriting the file is the
  fallback for handlers that fail the check, such as network file
  systems.
- **Extending a file is the VFS's job.** `Seek()` past the end fails on
  every file system tested, and PFS3 does not zero the space when a file
  is grown. So before any write beyond the current end the VFS writes
  zeros up to the target offset itself. Without this, a database on PFS3
  could read old disk contents in a gap.
- **Sync:** dos.library's `Flush()` only empties the handle's buffer. A
  real flush is the `ACTION_FLUSH` packet sent directly to the file
  system. All five file systems accept it. On FFS up to V40 (OS 3.1) the
  packet returns before the data is written, so it is an ordering point
  and not a durability guarantee; this was fixed in V43. SFS journals
  metadata only. The crash tests found that PFS3 and SFS can report a flush
  done when the disk failed under it, and that FFS 40 itself is not
  crash-safe; `docs/durability.md` has the details.
- **File size limit: 2 GB, and that is final on OS 3.x.** dos.library has
  no 64-bit file calls in any 3.x release, and PFS3's 64-bit packets
  exist only in its OS4 and MorphOS builds. The first draft's "64-bit
  file access later" has nothing to build on for 68k.
- **Temporary files** go to `T:` if it exists and `RAM:` if not. The check
  is made with DOS requesters switched off (`pr_WindowPtr` of -1): asking
  about a missing volume otherwise puts up a "please insert volume" requester
  that nobody can answer, which hung the first test run on a bare boot
  environment. The library never lets DOS ask the user anything on its own
  account; only a database path the caller named may do that.
- **Other details:** no temporary files in the default build unless
  SQLite spills (temporary tables live in memory); full path names
  through `NameFromLock()`; time through the integer-millisecond VFS call
  from `DateStamp()` with the epoch corrected (the existing port shipped
  an eight-year error here); random seed from the system clock and task
  address.

### Clients

- **`sqlite3` shell,** linked against the shared library.
- **Link-library stub** (`libsqlite3.a` that forwards to the shared
  library), so ported software that expects to link SQLite needs no
  source changes. Also needed wherever a client takes the address of a
  library function.
- **MicroPython `sqlite3` module,** a subset of Python's DB-API, on the
  existing Amiga MicroPython port.
- **ARexx host:** open, execute, and fetch rows into stem variables, so
  scripts can use databases. Nothing like it exists.
- BeeBase, Odyssey and the Hollywood plugin could move to the shared
  library; that is their authors' choice, and worth a courtesy note once
  it works. BeeBase needs sharing between its own instances, which the
  lock table provides on one machine, and over a network, which it does
  not.

## Testing

- **volamos is the runner.** The shell and test programs are CLI
  binaries, so the bulk of testing runs under volamos on the host at
  speed. It loads libraries, so the shared library is tested the same
  way, and the project doubles as a test load for volamos. Copperline
  and real hardware run a subset for timing and for the real file
  systems.
- **Differential against host SQLite of the same version.** The main
  correctness test is the public sqllogictest corpus (622 files, 1.1 GB,
  7.2 million queries). Its runner is plain C with no Tcl and bundles its
  own SQLite, which is replaced with ours. The same scripts run through
  the Amiga build and the host build, results compared exactly. The
  Phase 0 smoke test already does this on a small scale.
- **SQLite's own shell-script tests.** New in 3.55.0, `sqlite3
  --runtests` runs tests written as plain SQL scripts; the source tree
  has about thirty. They need only the shell.
- **SQLite's C test programs:** `speedtest1` for timings (and for
  deciding the FPU and `-O2` questions), `fuzzcheck` with its bundled
  database corpus.
- **SQLite's Tcl suite** is not planned, but Gutmann showed it can be run
  on 68k through an ixemul Tcl, and his result log is a reference for
  which failures are inherent to the platform.
- **Boundary tests:** every 64-bit, double, varargs and callback entry
  point called from GCC and from vbcc, with and without FPU code
  generation. SAS/C if a copy can be run under volamos.
- **Multi-client tests:** two connections in one program; several
  programs reading one database; a writer and readers with busy handling;
  a program outside the library refused; a client killed while holding a
  lock; a client exiting with connections open.
- **File system behaviour tests** (a small program, run on FFS, PFS3,
  SFS, RAM: and a host-directory mount): exclusive hold enforced,
  `SameLock()` identity, `SetFileSize()` shrinking and its error report,
  the flush packet.
- **Crash tests:** Copperline fault injection and fstest during commits,
  on FFS, PFS3, SFS and PhxFS, checking the database opens and passes its
  integrity check afterwards.
- **Resource measurements** recorded per release: library size, memory
  for a small database, stack depth for the test corpus, and timings on
  68030 and 68060 settings.

## Phases

**Phase 0 (1–2 weekends, before design is fixed). Mostly done.**

Done: Gutmann's archive fetched and inspected. Current amalgamation
compiled with GCC 16.2 and `SQLITE_OS_OTHER`, run against an in-memory
database under volamos, and compared with the host; code size, runtime
dependencies and memory recorded. Existing libraries on OS4, MorphOS and
AROS checked. The 32-bit build decided (dropped).

Also done: stack depth measured per construct; `speedtest1` timings for
soft float against FPU code and `-Os` against `-O2`; the file system
behaviour probe, run on real Kickstart 3.1 against RAM:, FFS, PFS3 and
SFS; and SQLite's handling of a busy result from `xOpen`.

Phase 0 is complete.

**Phase 1 (3–4 weekends, was 2–3). Done** (code in `src/`, tests in `test/`,
design in `docs/locking.md` and `docs/stack.md`).

Built: the lock manager; the VFS with the in-library lock table and the
exclusive outside hold; mutexes on exec semaphores; memory from an exec pool;
a statically linked `sqlite3` shell; an exit handler that releases files for
programs that link statically; test programs for the host and for AmigaOS.

Results:

- **Lock manager:** agrees with an independent model of SQLite's own Unix
  locking over 6 million random operations.
- **Host:** the VFS tests pass, including under ThreadSanitizer and
  AddressSanitizer, which found two real bugs in my first version (static
  mutexes re-initialised on every allocation; RESERVED wrongly refused while
  another connection waited at PENDING).
- **Differential:** all 550 sqllogictest scripts checked out (about 920 MB of
  the corpus) give identical results from stock SQLite 3.55.0 and from ours.
  The 68k build passes a one-in-five sample of the same scripts under volamos,
  110 of 110. The shell writes databases the host's `sqlite3` reads, and the
  other way round.
- **Real AmigaOS** (Copperline, Kickstart 3.1, real handlers): the in-guest
  suite passes on RAM:, an FFS floppy, an FFS partition, PFS3 and SFS, 74
  checks and no failures on each. It includes real lock enforcement (an
  outsider is refused while the library holds a database, and the library
  gets "busy" when an outsider holds one), identity through assigns,
  hot-journal recovery, a killed client, and four concurrent processes doing
  bank transfers. A program that quits mid-transaction releases its files and
  the next program finds the transaction rolled back; without the exit
  handler the next open gets "busy", which is the reason for it.

What Phase 1 found that changed the plan, all folded in above: callers start
with a 4 KB stack (so the library stack switch is essential); a depth limit
of 50 fails real SQL (now 200, with a 128 KB stack); a missing `T:` makes DOS
put up a requester (temporary files fall back to `RAM:`); static programs
must release their files at exit; and an FFS volume left unflushed makes the
*next* process meet a "Volume is not validated" requester, which is DOS
behaviour the test rig now avoids by flushing before it exits.

Not done in Phase 1, by design: `sqlite3.library` itself, per-opener tracking
and the dead-client reaper (Phase 2); our own soft-float routines (Phase 2,
the static programs still use `mathieeedoubbas.library`); crash tests with
fault injection; the stack-size setting.

**Phase 2 (3–4 weekends). In progress.** Library packaging: the interface generator
(SFD, header with inline wrappers, stubs, append-only entry list),
single-data library with per-opener tracking and the dead-client reaper,
stack switching with the stack size as a setting, our own soft-float
routines (so the library needs only exec, dos and timer); shell and stub
relinked against it; multi-program tests; vbcc boundary tests; crash tests
with fault injection.

Done so far (design in `docs/interface.md`, `docs/locking.md`, `docs/stack.md`,
`docs/softfloat.md`):

- **Interface:** `tools/genif.py` makes the SFD (committed; `make check-interface`
  compares), the client header with inline wrappers for 64-bit, double and
  `...` calls, the library's entry code and the append-only vector list
  (253 entries). sfdc makes the inlines, protos and stubs from the SFD.
- **Library:** one data segment; a base per opener, with the connections each
  opener makes tracked and closed at `CloseLibrary()`; the dead-client reaper
  (a token on the opener's task, since a dead task's address is reused at once).
  Deep entries switch to a library stack when the caller's is short; its size
  is `ENV:sqlite3/stack`.
- **Soft-float** written here (`src/softfloat.c`): IEEE results checked against
  the host's hardware, on the host and on the 68k. About 2.5 times slower than
  `mathieeedoubbas.library`, but the library needs no math library, and
  neither do clients that leave their arithmetic to SQLite (the shell still
  uses one, through libnix's `strtod`).
- **Link library** `libsqlite3.a`: stubs, the wrappers as functions, and an
  auto-open that checks the library's version.
- **Tests on Kickstart 3.1** (Copperline, 4 KB caller stack): the boundary
  client built with GCC and with vbcc gives the host's transcript exactly; a
  client that dies mid-write is cleaned up; up to 12 programs write one
  database at once while another dies mid-write, and every write arrives and
  the file passes `integrity_check`. That test found a race in the reaper
  (an interrupt moving a task between exec's lists made a live client look
  dead), now fixed. sqllogictest: the 68k build passes 55 of 55 sample scripts.

- **Shell** relinked: SQLite's `shell.c`, unchanged, over the library (313 KB
  against 962 KB static); its output matches the host shell's under volamos
  and on Kickstart 3.1.

- **Crash tests** (`tools/test-crash-on-amigaos.sh`, `docs/durability.md`):
  power cuts at 13 points under a writer on FFS, PFS3 and SFS, on Kickstart 3.1.
  No database was ever found inconsistent. `synchronous=EXTRA` needed the
  journal's deletion to be flushed (now done). On a driver that reports failed
  writes (Copperline's copperhf.device, the test's default), PFS3 and SFS with
  `EXTRA` lost no commit in 13 cuts each. Through the ROM's scsi.device, which
  reports a failed write as done (accepted, not ours to fix), a commit reported
  done at or after the cut can be lost (in up to 11 of 13 runs; with `FULL`,
  in 3 of 13, on top of the last commit, which `FULL` may roll back on any
  device). FFS 40 is not crash-safe itself:
  most cuts leave a volume its validator cannot repair. The flush reply is now
  checked on every file system except FFS before V43, not only from dos.library 43.
  Not yet run: PhxFS, and fstest.

- **Opening state for the lock table**: opening, upgrading and closing a
  file are done outside the table's mutex, the entry marked busy meanwhile;
  an open of the same name waits for it (`docs/locking.md`, One handle per
  file). A host test makes every open dwell 400 ms and checks that work on
  another file goes on meanwhile.

**Phase 3 (2–3 weekends).** MicroPython module, ARexx host, the CI
update job (proved by taking the next upstream release through it),
documentation with examples, Aminet release.

Total: about 9–13 weekends (was 8–12; the lock table moved in from
after release).

**After release, only on demand:** a yes or no on WAL; FTS5 and R-Tree.

## Risks

- **Size and memory.** Measured: about 540 KB of code, and 218 KB of heap
  for a small database. That is acceptable for the 68020-and-up target;
  the supported minimum RAM is set once the page cache defaults are
  chosen.
- **The boundary is forever.** A wrong choice for 64-bit, double or
  callback conventions cannot be fixed after release without breaking
  clients. Hence the 32-bit-only rule and the second-compiler test.
- **The lock table is the new complexity in 1.0.** A mistake there can
  corrupt a database shared by two connections. Mitigated by modelling it
  on SQLite's own in-memory VFS, and by the multi-client tests and
  sqllogictest runs with several connections.
- **Durability.** SQLite's guarantees rest on the file system's. On FFS
  under OS 3.1 a flush does not wait for the disk; the documentation has
  to say so.
- **Exclusive holds are enforced on every local file system tested**
  (RAM:, FFS, PFS3, SFS), which keeps other software out. Network file
  systems are untested, and Gutmann found Envoy does not enforce them;
  they are documented as unsupported for sharing. Third-party handlers
  such as FAT or SMB mounts are also unverified, and the library
  should check the hold works (a second open of the same file must be
  refused) and warn or refuse when it does not.
- **The table mutex was held while a file was opened.** A slow device
  stalled other tasks' lock calls for the time it took. Removed in Phase 2
  with an "opening" state on the table entry (`docs/locking.md`, One handle
  per file).
- **A client killed mid-transaction** leaves lock-table entries behind.
  Handled in Phase 2 by the dead-client reaper (`docs/locking.md`), with
  its known limits documented there.
- **Stack on hostile SQL.** Measured demand is small for ordinary
  statements but grows with nesting up to the compiled limits. The
  limits and the library stack size have to be set together, and a test
  must run every construct at its limit on the library stack.
- **C runtime inside a shared library.** Much reduced: the measured
  dependencies are a dozen stateless functions and libgcc helpers.
- **Upstream drift.** New SQLite releases may assume things GCC for 68k
  or the minimal runtime lack. Mitigated by keeping the amalgamation
  unmodified and re-running the differential on each bump. So far
  nothing in 3.34 to 3.55 has needed a change.
- **Toolchain drift.** The compiler is a release candidate that changes
  weekly. Pin the version in CI and re-run the corpus when it moves.

## Success criteria

- The sqllogictest corpus gives identical results on the Amiga build and
  the host build of the same SQLite version.
- Unmodified source written for the standard SQLite C API compiles and
  runs against the library with GCC, and the pointer forms work from
  vbcc.
- Two connections in one program, and connections from two programs, can
  read one database together; a second writer gets a busy result and its
  busy handler runs; a killed client does not leave the database locked.
- A program that does not use the library cannot open a database the
  library has open.
- A database written on the Amiga opens on a PC and the reverse.
- The crash tests end with a database that passes its integrity check on
  each tested file system, or the file system is listed as unsafe.
- The MicroPython module and ARexx host each run a documented example.
- A new upstream SQLite release goes from announcement to a tested pull
  request with no hand edits to SQLite's source or to the interface
  files, and a client built against the previous library runs unchanged
  on the new one.

## Open items

Closed by Phase 0: the contents and licence of the existing port; whether
an OS4 or MorphOS library exists; the 32-bit build; whether current
SQLite builds for 68k at all; the 1.0 locking scheme (lock table in the
library); the build (one file, soft float, `-Os`); the recursion limits
(expression depth 200, compound select and JSON 50) and library stack
(128 KB); soft float carried in the library. The last four agreed
2026-12-09. Also closed: whether exclusive holds work on
local file systems (they do), whether `SetFileSize()` works (it does), and
whether SQLite passes a busy result from a failed open (it does).
Closed by Phase 2: the soft-float routines are written here
(`src/softfloat.c`, public domain like SQLite); dead-client recovery is
designed and tested on Kickstart 3.1; vbcc's 64-bit integers and inline
library calls work (its client's transcript matches the host's).

Still open:

- R-Tree and FTS5: in or out of the default build.
- Crash behaviour: what survives a power cut on each file system, and
  whether the flush packet waits on FFS V40 (Copperline fault injection).
- How the library detects a file system that does not enforce the
  exclusive hold.
- SAS/C: how it returns doubles (the design does not depend on it, since
  doubles never cross in registers).
- Minimum OS version: 3.x is the target. `OpenFromLock()`, `SameLock()`
  and `SetFileSize()` are all 2.0 calls, so 2.04 may work; not a goal.
- Whether the MorphOS `sqlite.library` has been updated since 3.7.16.2.
