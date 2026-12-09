# Proposal: sqlite3.library, SQLite as an AmigaOS Shared Library, with Clients

**Status:** Candidate (Dec 2026). Initial target AmigaOS 3.x on 68k (68020 or better)
**Feasibility estimate:** High (~80%) for the library with SQLite's default rollback journal, whole-file locking and the shell as first client; multi-program locking and write-ahead logging are later options (~50% for WAL)
**Dependencies:** SQLite amalgamation (public domain, current 3.53 series); AmigaPorts `m68k-amigaos-gcc` 16.2; Steffen Gutmann's SQLite 3.34.0 Amiga port as prior art and possible source of the OS layer (ask first; no licence stated); vamos and Copperline for testing; fstest for crash tests; the MicroPython Amiga port as a client

## Summary

Build current SQLite as `sqlite3.library`, one shared copy for every
program on the machine, with a header that keeps the standard SQLite C
API so existing code compiles against it unchanged. Ship clients with it:
the `sqlite3` shell, a link-library stub for ported software, a
MicroPython `sqlite3` module and an ARexx host.

A shared library is worth more here than the usual disk and memory
saving. Because every client goes through one piece of code in one
address space, the library can later do things a statically linked SQLite
on the Amiga cannot: lock databases between programs in memory, and
possibly support write-ahead logging. The first release keeps locking as
simple as possible (one writer or many readers per file, enforced by
AmigaDOS) and adds those only if there is demand.

## Prior art

- **SQLite 3.34.0 for Amiga** (Steffen Gutmann, Aminet biz/dbase, readme
  dated January 2021): 68k AmigaOS 3.0+, OS4, MorphOS, AROS; built with
  gcc 3.4, no ixemul; a library and the `sqlite3` shell, with an
  `os_amiga.c` OS layer and a diff against upstream. Stated limits: no
  write-ahead logging, no loadable extensions, 2 GB files, locking by
  `.lock` files because FFS has no record locking, VACUUM by rewriting
  the file where the file system cannot truncate. The readme does not say
  whether the library is shared or static; nothing in the listing is a
  `.library`. The archive could not be downloaded from the planning
  environment, so its contents are the first thing to check.
- **Clients of that port:** SQLMan (database manager, updated 2025), a
  Hollywood plugin.
- **Older ports:** SQLite 2.0.3 (Geek Gadgets, 2001), 3.2 and 3.3 for
  MorphOS and OS4 (2006).
- **AmiDB** (GitHub): a separate SQLite-like engine for 68000 machines,
  not SQLite, no joins yet. Different goal.
- Nothing found that is a 68k shared library, or newer than 3.34.

## Design

### Build and upstream tracking

- The amalgamation is compiled unmodified with `SQLITE_OS_OTHER=1`, which
  removes the Unix and Windows layers. Everything Amiga-specific lives in
  separate files using SQLite's official extension points: a VFS, a mutex
  implementation, and memory methods. Moving to a new SQLite release is
  then a matter of dropping in the new amalgamation and re-running the
  tests.
- Default build `-m68020-60 -msoft-float`, so one library serves machines
  with and without an FPU. An FPU-tuned build is an optional second file
  if measurements justify it.
- The library is built without C startup code. The small set of C
  runtime functions SQLite needs (memory and string functions, 64-bit
  arithmetic helpers, number formatting) is linked in or supplied, with
  no per-process C library state.
- Compile-time options are chosen for size: JSON kept (it is built in),
  full-text search and R-Tree decided by measured size in Phase 0,
  loadable extensions off at first.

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
  are taken from the SQLite release (3.53.4 gives version 53, revision 4),
  with the project's own build number in the version string, so a client
  can ask for "at least SQLite 3.50" in `OpenLibrary()`.
- **An update job in CI.** On a schedule it checks for a new upstream
  release, fetches the amalgamation, builds with the pinned compiler,
  runs the differential test corpus under vamos against host SQLite of
  the same version, and opens a pull request carrying the results, the
  list of interface changes and the change in library size. A person
  reviews and merges; the existing Aminet release action publishes.
- **Known differences are written down.** Tests that legitimately differ
  on the Amiga (path syntax, features switched off) are listed in a file
  with reasons, so a new failure stands out.
- **Size is tracked per release.** SQLite grows; when a release pushes
  the library past a set budget, the pull request says so and features
  are reviewed.

### A 32-bit-only build (to investigate, not assumed)

SQLite's integer types can be overridden at compile time, so a build
whose internal "64-bit" type is 32 bits may be possible and would be
smaller and faster on 68k, where every 64-bit multiply and divide is a
software routine. Before it is offered, Phase 0 must establish:

- whether current SQLite supports or merely tolerates such a build (the
  options are recalled as existing; their status in the 3.53 series is
  unverified);
- file compatibility: integers above 32 bits, row IDs, and the date and
  time functions all use the 64-bit type, so a database written on a PC
  could hold values a 32-bit build cannot read correctly;
- the actual gain, measured as size and speed against the normal build
  on the same test corpus.

If it is offered at all, it is a separate optional library file with the
same interface (the boundary below never passes 64-bit values, so one
header serves both), clearly labelled as not fully compatible with
databases from other machines. The normal 64-bit build is the default
and the one tested against host SQLite.

### The library boundary

The rule: **library entry points take and return only 32-bit values and
pointers, and the header restores the standard API on top of them.**

- **64-bit integers.** GCC has them, but the tools that describe Amiga
  library calls (FD and SFD files, and the stub generators) do not, and
  other compilers differ or lack the type. Each 64-bit argument crosses
  as two 32-bit halves, and each 64-bit result comes back through a
  pointer. Inline functions in `sqlite3.h` split and join, so
  `sqlite3_bind_int64()`, `sqlite3_column_int64()` and the rest look
  exactly as upstream to GCC and VBCC clients. A compiler with no 64-bit
  type (SAS/C) calls the pointer forms directly.
- **Doubles.** The same treatment: a double crosses as its two 32-bit
  halves or by pointer, never in an FPU register, so clients built with
  and without FPU code generation use the same library.
- **Variable-argument calls** (`sqlite3_mprintf`, `sqlite3_snprintf`,
  `sqlite3_log`, `sqlite3_config`, `sqlite3_db_config`): the library
  exports array-argument forms; the header provides the varargs spellings
  as wrappers.
- **Callbacks into client code** (the `sqlite3_exec` callback, custom SQL
  functions, collations, busy and progress handlers, authorisers): called
  with the standard C stack convention, as SQLite does internally. The
  documentation states what that requires of the client (a function built
  for stack arguments; `__saveds` or equivalent if the client uses a
  small-data model).
- **SFD-defined,** so stubs, inlines and pragmas are generated for each
  compiler, and OS4, MorphOS and AROS builds remain possible later.
- These choices are permanent once released, so Phase 2 includes calling
  the library from a second compiler before anything ships.

### Shared state

- **Thread-safe build.** Many tasks call one copy of the code, so SQLite
  is built in its serialised mode with a mutex implementation on exec
  semaphores.
- **Global configuration belongs to the library.** It configures SQLite
  once at start. A client's `sqlite3_config()` cannot be allowed to change
  the allocator or threading mode under other programs, so those options
  return an error; per-connection settings (`sqlite3_db_config`, pragmas)
  work as normal.
- **Per-opener tracking.** Each `OpenLibrary()` gets its own base, and the
  library records which connections belong to it. Connections and
  statements still open at `CloseLibrary()` are finalised and closed, so a
  program that exits untidily does not leave a database locked.
- **Memory.** SQLite's allocator is pointed at exec memory pools. The
  page cache default is small and set from prefs under `ENV:`, with a
  heap limit derived from free memory.
- **Callers must be processes,** not bare tasks, since the library does
  DOS I/O on their behalf.
- **Stack.** SQLite's parser and query planner are stack-hungry. Entry
  points that can go deep check the caller's free stack and switch to a
  library-owned stack when it is short, so clients are not required to
  raise their stack size.

### The Amiga VFS

Written fresh, or adapted from Gutmann's `os_amiga.c` if he agrees and
the licence allows; either way his diff is the map of known problems.

- **Locking in 1.0: whole-file, by AmigaDOS.** Most SQLite databases are
  one file used by one application, so the first release does not
  implement SQLite's fine-grained locking at all. A connection opened for
  writing holds the database file exclusively for as long as it is open; a
  read-only connection holds it shared. DOS enforces this itself: a
  second writer, or a reader while a writer has the file, is refused, and
  the library reports that as the database being busy. No lock table, no
  `.lock` files, nothing to clean up after a crash, and two programs can
  never corrupt one database. The cost is that a database being written
  by one program cannot be opened by another at the same time (for
  example, inspecting a running application's database in the shell).
- **Later, only if that cost proves real: locking in memory.** The
  library keeps a table of open databases keyed by file identity
  (compared with `SameLock()`), holding SQLite's shared, reserved, pending
  and exclusive states, so several programs can read and write one
  database through the library.
- **Later, with it: write-ahead logging.** WAL needs memory shared
  between processes for its index, which on the Amiga can be memory owned
  by the library. It would work only between clients of the library on
  one machine.
- **Statically linked SQLite** (the existing port) uses `.lock` files and
  ordinary shared opens. Under the 1.0 scheme the library's exclusive hold
  keeps such programs out while a writer has the file; whether to honour
  their `.lock` files as well is decided when the archive has been
  inspected.
- **Truncation:** `SetFileSize()` where the file system supports it,
  rewrite as the fallback.
- **Sync:** the strongest flush the file system offers, with the
  durability limits of each file system documented plainly. FFS and
  PFS3 give weaker guarantees than SQLite assumes.
- **Other details:** temporary files in `T:`; full path names through
  `NameFromLock()`; time from `DateStamp()` with the epoch corrected (the
  existing port shipped an eight-year error here); random seed from the
  system clock; 2 GB file limit at first, 64-bit file access later where
  the OS and file system provide it.

### Clients

- **`sqlite3` shell,** linked against the shared library.
- **Link-library stub** (`libsqlite3.a` that forwards to the shared
  library), so ported software that expects to link SQLite needs no
  source changes.
- **MicroPython `sqlite3` module,** a subset of Python's DB-API, on the
  existing Amiga MicroPython port.
- **ARexx host:** open, execute, and fetch rows into stem variables, so
  scripts can use databases.
- SQLMan and the Hollywood plugin could move to the shared library;
  that is their authors' choice, and worth a courtesy note once it works.

## Testing

- **Differential against host SQLite of the same version.** SQLite's own
  Tcl-driven suite needs a Tcl port, so the main correctness test is the
  public sqllogictest corpus: the same scripts run through the Amiga
  build and through the host build, results compared exactly.
- **vamos for volume.** The shell and test runner are CLI binaries, so
  most of the corpus runs under vamos on the host at speed; Copperline and
  real hardware run a subset for timing and for the real file systems.
- **Boundary tests:** every 64-bit, double, varargs and callback entry
  point called from GCC and from a second compiler.
- **Multi-client tests:** several readers on one database; a second
  writer refused; a client killed while holding the file; a client exiting
  with connections open.
- **Crash tests:** Copperline fault injection and fstest during commits,
  on FFS, PFS3, SFS and PhxFS, checking the database opens and passes its
  integrity check afterwards.
- **Resource measurements** recorded per release: library size, memory
  for a small database, stack depth for the test corpus, and timings on
  68030 and 68060 settings.

## Phases

**Phase 0 (1–2 weekends, before design is fixed).** Fetch and inspect
Gutmann's archive; contact him about the OS layer and about his plans.
Compile the current amalgamation with GCC 16.2 and `SQLITE_OS_OTHER`, run
it against the in-memory VFS under vamos, and record code size, memory
and stack use. Check whether `sqlite3.library` already exists on OS4 or
MorphOS and, if so, match or avoid its interface. Decide the build
options.

**Phase 1 (2–3 weekends).** VFS with whole-file locking, memory methods,
mutexes; statically linked shell running under vamos and
Copperline; sqllogictest differential green.

**Phase 2 (3–4 weekends).** Library packaging: the interface generator
(SFD, header with inline wrappers, stubs, append-only entry list),
per-opener tracking, stack switching; shell and stub relinked
against it; second-compiler boundary tests.

**Phase 3 (2–3 weekends).** MicroPython module, ARexx host, the CI
update job (proved by taking the next upstream release through it),
documentation with examples, Aminet release.

Total: about 8–12 weekends.

**After release, only on demand (about 2 weekends):** in-memory locking
for several programs on one database, then a yes or no on WAL.

## Risks

- **Size and memory.** SQLite is a large library for a 68k machine.
  Phase 0 measures it before anything else is built; the supported
  minimum (CPU and RAM) is set from those numbers.
- **The boundary is forever.** A wrong choice for 64-bit, double or
  callback conventions cannot be fixed after release without breaking
  clients. Hence the 32-bit-only rule and the second-compiler test.
- **Durability.** SQLite's guarantees rest on the file system's. On FFS
  they are weaker than users will assume; the documentation has to say so.
- **Whole-file locking may be too coarse** for someone's use (a server
  process and a reporting tool on one database). The in-memory scheme is
  the answer, kept in reserve.
- **How DOS exclusive and shared holds behave on each file system**
  (FFS, PFS3, SFS, RAM:, network file systems) needs checking in Phase 1;
  the scheme depends on them being enforced.
- **C runtime inside a shared library.** Any hidden dependence on
  per-process C library state is a bug that shows up only with two
  clients. Mitigated by building without startup code and testing with
  several clients from the start.
- **Upstream drift.** New SQLite releases may assume things GCC for 68k
  or the minimal runtime lack. Mitigated by keeping the amalgamation
  unmodified and re-running the differential on each bump.

## Success criteria

- The sqllogictest corpus gives identical results on the Amiga build and
  the host build of the same SQLite version.
- Unmodified source written for the standard SQLite C API compiles and
  runs against the library with GCC, and the pointer forms work from a
  second compiler.
- A second program opening a database that another has open for writing
  is refused cleanly with a busy result, readers can share a database,
  and a killed client does not leave it locked.
- A database written on the Amiga opens on a PC and the reverse.
- The crash tests end with a database that passes its integrity check on
  each tested file system, or the file system is listed as unsafe.
- The MicroPython module and ARexx host each run a documented example.
- A new upstream SQLite release goes from announcement to a tested pull
  request with no hand edits to SQLite's source or to the interface
  files, and a client built against the previous library runs unchanged
  on the new one.

## Open items

- Contents and licence of the existing port's archive and `os_amiga.c`.
- Whether an OS4 or MorphOS `sqlite3.library` exists and what its
  interface is.
- VBCC's conventions for 64-bit and double values (the design does not
  depend on them, but the header's inline forms do).
- Minimum OS version: 3.x is the target; whether 2.04 works falls out of
  which DOS calls the VFS needs.
