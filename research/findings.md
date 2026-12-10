# sqlite3.library research findings

Started 2026-12-09. Working notes against `proposal.md` (copied here from Downloads).
"Measured" means run in this session; "read" means seen in a file or page; anything else is marked.

## Corrections to the proposal

| Proposal says | Found |
|---|---|
| Current SQLite is the 3.53 series | **3.55.0** (source ID dated 2026-12-07) is current on sqlite.org |
| Gutmann archive has no licence stated | `src/os_amiga.c` opens with SQLite's own blessing: "The author disclaims copyright to this source code." The readme has no licence text, but the file itself is a public-domain dedication. Asking is now a courtesy, not a blocker |
| Unknown whether his library is shared or static | **Static.** `build-m68k-amigaos/lib/libsqlite3.a` (807,528 bytes), shell 787,356 bytes, built `THREADSAFE=0` |
| His locking is by `.lock` files | The default is "object-in-use" locking using three files (`.slock`, `.rlock`, `.plock`) held open, tested with `DeleteFile()`. `LockRecord()` is used instead where the file system supports it (he found RAM: only). A plain dot-lock style also exists |
| Nothing is a shared library | True for 68k, OS4 and AROS. **MorphOS ships `sqlite.library`** (base `SQLiteBase`), a real Exec library, SQLite 3.7.16.2 as of the 2015 data found |
| Nothing newer than 3.34 | The MorphOS SDK's static `libsqlite3.a` was reported as 3.38.0 (not verified here) |
| SQLMan is a client of Gutmann's port | SQLMan is a Hollywood program; the Hollywood plugin embeds SQLite **3.6.1**. The real clients of the 3.34 port are BeeBase (Gutmann's own) and Odyssey on OS4 |
| Toolchain: GCC 16.2 | Not installed natively (`/opt/amiga` has 6.5.0b). Docker images `stefanreinauer/amiga-gcc:gcc-v16.2` (reports 16.2.1b, "AmigaDev 16.2-rc23") and `berniecodewiz/m68k-amigaos-gcc:16.2-rc27` are present locally |

## Phase 0 measurements (measured)

Unmodified 3.55.0 amalgamation (SHA3 checked against the download page), GCC 16.2.1b in the
`stefanreinauer/amiga-gcc:gcc-v16.2` image, `SQLITE_OS_OTHER=1`. Scripts in `phase0/`.

It compiles with **zero warnings and no source changes**. None of Gutmann's gcc 3.4 workarounds
in core files are needed.

Object size of `sqlite3.o` (text / data / bss, bytes):

| Build | text | data | bss |
|---|---|---|---|
| Defaults, serialised, `-Os -m68020-60 -msoft-float` | 579,928 | 6,256 | 652 |
| Same at `-O2` | 859,656 | 6,196 | 652 |
| Size-trimmed option set ("trimmed" below), `-Os` | 548,980 | 6,180 | 648 |
| trimmed, JSON omitted | 518,372 | 4,712 | 648 |
| trimmed + FTS5 | 667,956 | 6,780 | 648 |
| trimmed + R-Tree | 572,272 | 6,300 | 648 |
| trimmed + math functions | 549,872 | 7,320 | 648 |
| trimmed, `-m68881` | 547,588 | 6,180 | 648 |
| trimmed, `-m68000` | 560,088 | 6,180 | 648 |
| trimmed, `SQLITE_INT64_TYPE=long` + `SQLITE_32BIT_ROWID` | 514,064 | 6,168 | 640 |

So: JSON costs about 31 KB, FTS5 119 KB, R-Tree 23 KB. `-O2` costs 280 KB over `-Os`.
An FPU build saves 1.4 KB of code (speed not yet measured).

The 32-bit-integer build **compiles** (193 warnings) and saves only 35 KB (6%). It has not been
run. On size alone it does not justify a second, incompatible library; speed is the remaining
argument and is unmeasured.

C runtime the amalgamation needs in this configuration (from `nm -u`):

- `malloc free realloc` (go away with custom memory methods plus `SQLITE_ZERO_MALLOC`)
- `localtime` (goes away with `SQLITE_OMIT_LOCALTIME`, or is supplied from locale.library)
- `memchr memcmp memcpy memmove memset strchr strcmp strcspn strlen strncmp strrchr strspn`
- libgcc: 64-bit integer helpers (`__muldi3 __divdi3 __moddi3 __udivdi3 __umoddi3`, shifts),
  double conversion helpers, and with soft float the double arithmetic and compare helpers
- `sqlite3_os_init`, `sqlite3_os_end`

No stdio, no math library, no errno, no ctype. The "no per-process C library state" goal looks
easy to meet.

Smoke test (`phase0/smoke.c`: stub VFS, `:memory:` database, 14 statements covering 64-bit
integers, floats, JSON, dates past 2038, joins, window functions, printf, integrity check),
linked with libnix, run under volamos:

- Executable 628,900 bytes soft float, 632,324 bytes FPU.
- **Output is byte-identical to host SQLite 3.55.0 built from the same amalgamation**, for both
  the soft-float (68020) and FPU (68040) builds.
- Heap high-water 217,552 bytes for a 2,000-row table with one index.
- Stack: deepest use measured at about 4.9 KB below `main`. **Treat as unverified**: the figure is
  lower than expected and the stack bounds were taken from `pr_ReturnAddr` under volamos. Needs
  repeating with deeper queries and on Copperline before the stack-switching design relies on it.
- Host vamos is broken (`machine68k` package missing); volamos was used. The GCC image also
  carries a working vamos.

## Gutmann's 3.34.0 port (read from the archive)

Archive: Aminet `biz/dbase/sqlite-3.34.0.a-amiga.lha`, 22.5 MB, full source tree plus builds for
m68k, OS4, MorphOS, AROS i386 and x86_64. Re-uploaded in 2025.

- `src/os_amiga.c`: 2,535 lines, modelled on `os_unix.c`, public-domain blessing header.
- `amiga-diff.txt`: 2,251 lines. Core-file changes are almost all gcc 3.4.0 workarounds
  (unsigned char to 64-bit conversions, `u16` parameters), plus:
  - `SQLITE_2_BYTE_ALIGNED_MALLOC`, a new option he added to `sqliteInt.h` to relax
    `EIGHT_BYTE_ALIGNMENT`. Worth checking how current SQLite behaves with 68k's 2-byte struct
    alignment when assertions are on; the release build ran correctly here.
  - a rename of a variable called `mask` in `pragma.c` (name clash on m68k).
- Build options: `OMIT_LOAD_EXTENSION`, `OMIT_WAL`, `OS_OTHER`, `DISABLE_LFS`, `PTRSIZE=4`,
  `BYTEORDER=4321`, `-O2`.
- He keeps a list of open files and closes them at `exit`, because AmigaOS does not. The
  per-opener tracking in the proposal is the same idea at library level.
- His notes on DOS behaviour, all to be re-tested rather than trusted:
  - `LockRecord()` works on RAM:, not on OFS/FFS, not on UAE host directories, not on MorphOS.
  - `SetFileSize()` "unsupported by most file systems (OFS, FFS)".
  - Locking by `Lock()` works on one machine but **fails over Envoy**.
  - `Open(MODE_READWRITE)` succeeds on a file another handle holds via `MODE_NEWFILE` over Envoy.
    This bears directly on the proposal's whole-file scheme: exclusive holds may not be enforced on
    network file systems.
- He ran SQLite's Tcl test suite on 68k using an ixemul port of Tcl 8.6.10 (needs 500 KB stack);
  `build-m68k-amigaos/test-out.txt` (9 MB) is the result log. A Tcl-driven run is therefore
  possible, contrary to the proposal's assumption that it is out of reach.
- BeeBase needs multi-instance and network locking, which is why his port has real locking. The
  1.0 whole-file scheme would not suit BeeBase.

## Existing libraries and clients (from the web research agent; pages read by it, not by me)

- **MorphOS `sqlite.library`**: 190 functions, plain `sqlite3_*` names, PPC SysV calls through the
  base, 64-bit and double passed by value. Varargs handled by exporting `va_list` forms, five of
  them invented (`sqlite3_vconfig`, `sqlite3_db_vconfig`, `sqlite3_test_vcontrol`, `sqlite3_vlog`,
  `sqlite3_vtab_vconfig`). Headers are public at morphos-team.net/sdk; the FD file is not. Since it
  is called `sqlite.library`, the name `sqlite3.library` does not collide, and its PPC-native
  convention cannot be matched on 68k anyway. Its naming of the `v*` forms is worth copying.
- **OS4**: static only (os4depot `sqlite.lha`, 3.34.0, a 2025 rebuild of Gutmann's source).
- **AROS**: contrib has 3.2.2 as a program, no library.
- **Hollywood plugin 1.2 (2017)**: SQLite 3.6.1 compiled in, on every platform.
- **No ARexx SQLite host found** anywhere.
- AmiDB is an unrelated engine.

## Amiga library ABI and DOS behaviour (from the web research agent; pages read by it, not by me)

Main sources: AmigaPorts toolchain docs (github.com/AmigaPorts/m68k-amigaos-gcc, `doc/`), AmiSSL
source (github.com/jens-maus/amissl), Thomas Richter's AmigaDOS manual (Aminet
`docs/misc/rkrm-dos.pdf`, covers V47), pfs3aio source, the vbcc m68k manual.

### Consequences for the design

- **`MODE_READWRITE` takes a shared lock, not an exclusive one** (since V36). The 1.0 writer hold
  has to be `Lock(EXCLUSIVE_LOCK)` followed by `OpenFromLock()`. `ChangeMode()` on file handles is
  documented as unreliable, so a connection cannot upgrade from shared to exclusive in place.
- **The per-opener library template does the wrong thing for us.** libnix `-ramiga-libr`
  (`libinitr.c`) and AmiSSL both copy the whole data segment for each `OpenLibrary()`. SQLite's
  global state must be one copy shared by all openers (one configuration, one mutex set, later one
  lock table). So: a plain single-data-segment library (`-ramiga-lib` style) with a small
  hand-made per-opener base that only carries the connection list. My inference, not the agent's.
  Measured data+bss is under 7 KB, so the 64 KB small-data limit is not an issue either way.
- **Stack switching at entry has a direct precedent.** AmiSSL's `callLibFunction` checks free
  stack against a minimum and calls through exec `StackSwap()` when short. The toolchain's
  `__stackext` is accepted but ignored, so this must be done by hand. Reported pitfall: GCC 16
  optimised away stores that ixemul's StackSwap glue relied on; write the trampoline in assembly.
- **The 32-bit-only boundary rule is stricter than precedent, which is fine.** sfdc accepts
  register pairs (`d0-d1`) for one argument, and AmiSSL passes doubles and 64-bit values that way
  and returns `uint64_t` in D0:D1 (GCC and vbcc agree on that return convention). SAS/C clients
  need hi/lo macros. The proposal's "two halves in, pointer out" form works for all three and
  avoids sfdc's "multiregister ... probably broken" paths.
- **No structs by value across the boundary** (vbcc, GCC and SAS/C all return them differently).
  The SQLite C API has none, so nothing to do.
- **Callbacks on the stack, declared stdargs + saveds** is exactly what AmiSSL documents for OS3.
  SQLite's callbacks return `int` or `void`, never `double`, so the FPU-dependent double-return
  convention does not arise.
- **Varargs:** sfdc knows tagcall, printfcall and methodcall forms. Exporting `v*`/array forms and
  wrapping in the header (as MorphOS does) stays the simplest route.
- **AmiSSL per-task state** (hash keyed by `FindTask()`, explicit `InitAmiSSL()` per subprocess)
  is a model if per-task data is ever needed. SQLite has no errno-like state, so probably not.
- **AmiSSL's OS3 build** uses clib2 with `-nostdlib` and its own small runtime, `-m68020-40
  -msoft-float` and a separate `-m68060` build, and generates stubs with `sfdc --mode=stubs`.
  The toolchain repo has an `examples/library` template that tests under volamos.

### Compiler conventions

| | `long long` | `double` return | Notes |
|---|---|---|---|
| GCC 16 (AmigaPorts) | 8 bytes on stack; returned D0:D1 | FP0 with `-m68881`, else D0:D1 | large structs returned via A1 (GCC 6 used A0) |
| vbcc | 64-bit, returned D0:D1 | FP0 with FPU code unless `-no-fp-return` | small structs returned in D0/D1/A0/A1 |
| SAS/C 6 | none (not confirmed from a primary source) | not confirmed; believed D0:D1 or FP0 by math option | `#pragma libcall` max 14 register arguments |

GCC 16.2 is confirmed as the default branch of the AmigaPorts toolchain (`amiga16.2`); 6.5.0b and
13.4 are listed there as no longer supported.

### DOS and file systems

- **2 GB − 1 is the hard file size limit on OS 3.x.** No 64-bit dos.library calls exist in V47;
  pfs3aio's 64-bit packets are compiled only for OS4/MorphOS. The proposal's "64-bit file access
  later" has nothing to stand on for 68k today.
- **Sync:** `ACTION_FLUSH` is not exposed by dos.library and must be sent with `DoPkt()` (dos
  `Flush()` only empties the handle buffer). FFS V40 and earlier replied to it immediately, so on
  OS 3.1 FFS it is not a durability barrier; fixed in V43.
- **`SetFileSize()`:** FFS, RAM and pfs3aio implement it. The extended region is not zeroed, and a
  handler that lacks it may return 0, so check `IoErr()` for `ERROR_ACTION_NOT_KNOWN`. This
  contradicts Gutmann's "unsupported on OFS/FFS".
- **Record locking:** Richter says FFS and RAM support it; Gutmann found it failing on FFS;
  pfs3aio does not implement it. Not needed for the 1.0 scheme, but the conflict wants a test.
- **`SameLock()`** falls back to comparing `fl_Key` when the handler lacks `ACTION_SAME_LOCK`;
  pfs3aio implements it. Usable as the file-identity test for the later in-memory lock table.
- **Durability:** SFS journals metadata only (search-snippet level). FFS and PFS3 not verified.
- Not researched: SFS packet support, RAM-Handler enforcement quirks beyond `ChangeMode`.

## Native toolchain and runner (measured)

- `/opt/m68k-amigaos-gcc-16.2` is a native GCC 16.2.1b ("AmigaDev 16.2-rc22") and also carries
  vbcc (`vc`, `vbccm68k`, `vlink`), `sfdc`, `fd2pragma` and `vasm`. The `phase0/` scripts now use
  it by default (`TOOLCHAIN`, `SRC`, `OUT` environment variables); Docker is not needed.
- Sizes from it are about 1% larger than the rc23 container figures in the table above (trimmed
  `-Os`: 554,320 bytes text against 548,980). Smoke test output is identical to the container
  build and to host 3.55.0, soft float and FPU.
- **Updated to rc27 (same day):** still zero warnings, smoke test still identical to host for
  soft float and FPU. Code is about 3% smaller than rc22: default serialised `-Os` 569,080 bytes
  text, trimmed 539,008, no JSON 508,780, +FTS5 655,708, +R-Tree 562,212, `-m68881` 537,476,
  `-m68000` 546,388, `-O2` 857,372. Smoke executable 620,432 bytes (soft), 624,732 (FPU).
  **Use these as the current baseline**; the table above is rc23.
- **volamos is the runner for this project** (Simon's preference: it exercises volamos too, and
  it can load libraries, which Phase 2 needs).

## Stack depth (measured)

`phase0/stackprobe.c`, built by `phase0/probe.sh`: each statement runs after the free stack is
filled with a pattern, and the deepest overwritten byte is reported. Cross-checked against
`volamos --stack-report`, which tracks the lowest stack pointer itself: the two agree to within
the probe's own frame (346,296 against 346,552 bytes for the whole run), so the earlier 4.9 KB
smoke figure was right. Build: 3.55.0, `-Os`, soft float, GCC 16.2 rc27, default limits.

**Ordinary statements need under 5 KB.** On a 5,000-row table: create, insert, index, analyze,
group by, sort, window functions, correlated subquery, update, delete, like/glob, JSON, dates,
vacuum, integrity check, views, triggers, alter table all peaked between 2.9 and 4.7 KB. A
20-table and a 50-table join stayed under 3.8 KB. Recursive triggers 1,000 deep cost no extra
stack at all (3.5 KB).

**Nesting is what costs, linearly, and each kind has its own limit:**

| Construct | Stack per level | Default limit | Stack at default limit |
|---|---|---|---|
| Nested or chained expression (`((1+1)+1)`, `1+a+a`) | 264 bytes | 1000 (`SQLITE_MAX_EXPR_DEPTH`) | 264 KB (133 KB measured at 500) |
| Nested function calls | 308 bytes | same | 308 KB |
| `OR`/`AND` chain in WHERE | 72 bytes | same | 72 KB |
| Nested scalar subquery | about 600 bytes | same (counts several per level) | not reached: errors by depth 50 |
| Views on views, nested FROM subqueries | 344 / 184 bytes | same | 346 KB measured before the error |
| `UNION ALL` chain | 508 bytes | 500 (`SQLITE_MAX_COMPOUND_SELECT`) | 254 KB (104 KB measured at 200) |
| `UNION` chain with ORDER BY | under 30 bytes | same | 8 KB |
| Nested JSON | 88 bytes | 1000 (`SQLITE_JSON_MAX_DEPTH`) | 89 KB measured |

`-O2` uses about 8% more stack than `-Os` (374,924 bytes worst case against 346,552).

So an unmodified build can use about 350 KB of stack on hostile or machine-generated SQL, and
about 5 KB on everything a person would write. With the expression limit lowered to 100 the
expression and view rows top out at 15 to 37 KB; the compound-select and JSON limits are separate
compile-time settings and must be lowered too. The limits can combine (a 100-term compound select
of 100-deep expressions), so the budget is roughly the sum of the largest two.

(Superseded: this early suggestion was expression depth 100 with a 64 KB stack. The settings now
agreed are in "Stack at the shipped limits" further down: depth 200, 128 KB.) Callers with a normal
4 KB shell stack always get the switch; callers with plenty never pay for it.

## speedtest1 timings (measured)

SQLite's own `test/speedtest1.c` (3.55.0), `:memory:` database, built four ways by
`phase0/speed.sh` and run by `phase0/bench.sh` under
`volamos --clock-mhz N --cache --mem-wait a3640` with the real Workbench 3.1.4
`mathieeedoubbas.library` loaded. Times are emulated seconds as reported by speedtest1 itself.
Test sets: `main --size 5`, `fp --size 2`, `json --size 5`.

| Machine | Build | main | fp | json |
|---|---|---|---|---|
| 68030 25 MHz, no FPU | soft float, `-Os` | 412.5 | 274.7 | 87.4 |
| | soft float, `-O2` | 390.2 | 226.3 | 79.5 |
| 68030 25 MHz + FPU | soft float, `-Os` | 412.4 | 272.2 | 87.4 |
| | soft float, `-O2` | 390.2 | 223.4 | 79.5 |
| | FPU code, `-Os` | 414.6 | 258.9 | 87.9 |
| | FPU code, `-O2` | 380.7 | 207.2 | 79.8 |
| 68060 50 MHz | soft float, `-Os` | 31.1 | 21.5 | 7.7 |
| | soft float, `-O2` | 28.3 | 16.0 | 6.8 |
| | FPU code, `-Os` | 31.3 | 19.8 | 7.6 |
| | FPU code, `-O2` | 28.1 | 14.6 | 6.9 |

What it says:

- **FPU code buys almost nothing.** On the general workload it is within 1% either way. On the
  floating-point test set, which is the best case, it is 5 to 9% faster. SQLite converts between
  text and floating point with integer arithmetic, and that conversion is where the `fp` test
  spends its time. A second FPU-tuned library file is not worth shipping.
- **A soft-float build gains about 1% from a fitted FPU** through `mathieeedoubbas.library`
  (272.2 against 274.7 on `fp`), so that route is not a reason to depend on the library either.
- **`-O2` is 5 to 10% faster on general and JSON work and 18 to 26% faster on floating-point
  work,** for 290 KB more code (857 KB against 569 KB, about 50% larger) and 8% more stack.
- A 68060 at 50 MHz runs the same work about 13 times faster than the 68030 at 25 MHz in this
  model.

Limits of these numbers:

- They are from volamos's cycle model, not hardware. Comparisons within one machine row are the
  reliable part. The `a3640` memory-latency preset was measured on a 68040 board and is applied
  here to the 68030 as well, so the 68030 absolute times are probably pessimistic (12.6 cycles
  per instruction).
- `memcpy` (libnix calls `CopyMem`) and `malloc` (`Allocate`) ran natively at zero cycles in every
  variant: about 0.8 million calls in the `fp` run. Real times are longer by that work.
- Whether volamos's FPU instruction timings match a real 68882 or 68060 FPU has not been checked.
  A Copperline run of the `fp` set would settle it if the FPU question is ever reopened.
- All in memory: no file system cost is included.

**Decided 2026-12-09:** one library, soft float, `-Os`; the library carries its own soft-float
routines and does not use `mathieeedoubbas.library`. Recursion limits were first set to 50 with a
64 KB library stack; the sqllogictest corpus showed 50 is too low and they were revised the same
day, see "Stack at the shipped limits" below.

## Stack at the shipped limits (measured, revises the 50/64 KB figures above)

Phase 1 ran SQLite's sqllogictest corpus and found that an expression depth limit of 50 fails real,
machine-generated SQL: 12 of 26 scripts at 50, 2 at 100, none at 200 (also none at 500 or 1,000).
The limit was raised to 200 and the library stack to 128 KB (decided 2026-12-09).

Re-measured with the shipped configuration (`research/phase0/stackprobe.c`; the probe needs
`os_config()` now, so it is built with a wrapper `main`): worst single construct 71 KB (views nested
200 deep), nested functions about 66 KB, nested expressions about 55 KB, UNION ALL at 49 terms about
25 KB, ordinary statements under 5 KB; the whole probe run peaked at 71,356 bytes. A contrived
statement combining the two worst constructs would need about 137 KB. Full table: `docs/stack.md`.

## Soft float is not self-contained (measured)

The toolchain's libgcc supplies only the 64-bit integer helpers. The double helpers (`__adddf3`,
`__muldf3`, `__divdf3` and the rest) come from libnix, where they are calls into
**`mathieeedoubbas.library`**. Seen in volamos's exit report: the soft-float smoke test made
16,024 `IEEEDPMul` and 12,012 `IEEEDPAdd` calls.

Consequences:

- A soft-float `sqlite3.library` built this way depends on `mathieeedoubbas.library` (a standard
  Workbench disk library) and must open it itself; libnix's auto-open is startup code we do not
  link. Since that library uses an FPU when one is fitted, one soft-float build already benefits
  from an FPU, at the cost of a library call per operation.
- The alternative is to supply our own soft-float routines and have no such dependency.
- For timing under volamos, a real 68k `mathieeedoubbas.library` must be loaded with
  `--libs-dir`; volamos's native one runs in zero emulated cycles.

## volamos tools used for measurement

- `--stack-report`: lowest stack pointer per stack region, at trap granularity. Agreed with the
  in-guest pattern probe.
- `--clock-mhz N`: `ReadEClock` derived from emulated cycles, so timings are reproducible and
  independent of host load. The stub VFS (`phase0/stubvfs.c`) takes SQLite's clock from the
  EClock, so speedtest1's own per-test times are emulated time. The exit report gives total
  cycles, instructions and cycles per instruction.
- `--cache` and `--mem-wait a3640`: instruction- and data-cache and memory latency models, which
  make code size (`-Os` against `-O2`) show up in the timings.
- The exit report lists native library calls that cost zero cycles. For these binaries that is
  mainly `CopyMem` (libnix `memcpy`), and `Allocate`/`Deallocate` (libnix `malloc`). They are
  unbilled equally in every variant, so comparisons hold but absolute times are optimistic.
- `--libs-dir`: loads a real 68k library in place of the native one. Used for the math library
  now; it is how `sqlite3.library` itself will be loaded in Phase 2.
- `--jit` for fast functional runs (the 90-statement stack probe takes 36 s); `--sanitize` and
  `--dirty-heap` are available for the VFS and lock-table work.

## File system behaviour (measured on real AmigaOS)

**volamos cannot answer this.** Its volumes are host directories: in the first run every lock
and exclusive open came back "granted", and the docs confirm `LockRecord` is an always-succeeds
stub and `ACTION_FLUSH` returns "action not known". So these results come from Copperline running
real Kickstart 3.1 (A1200, exec 40.68, ROM FFS) with the real handlers. `phase0/fsprobe.c` is the
probe; `phase0/fs-matrix.sh` builds the images, runs one headless session per volume with
`copperline --run ... --exit-on-return` and prints the table. Reproduced from scratch with
identical results. Handlers: ROM FFS (V40), `pfs3aio` 3.1, `SmartFilesystem` 1.279 (68k).
PFS3 is identified by behaviour and size (it reports dos type `DOS\3`, not `PFS\3`).

| Check | RAM: | FFS floppy | FFS hard disk | PFS3 | SFS |
|---|---|---|---|---|---|
| `Lock(EXCLUSIVE)` + `OpenFromLock`, then any other open, lock, delete or rename | refused (202; rename 203) | same | same | same | same |
| Two `SHARED` locks, then `EXCLUSIVE` | refused | refused | refused | refused | refused |
| Second `Open(MODE_READWRITE)` on an open file | granted (shared) | granted | granted | **refused** | granted |
| `Lock(EXCLUSIVE)` while a `MODE_READWRITE` handle is open | refused | refused | refused | refused | refused |
| `DeleteFile` / `MODE_NEWFILE` on an open file | refused | refused | refused | refused | refused |
| `SameLock`: same file, other path, other file | correct | correct | correct | correct | correct |
| `SetFileSize` shrink and grow | works | works | works | works | works |
| Grown region reads as zero | yes | yes | yes | **no** | yes |
| `Seek` past end of file | fails | fails | fails | fails | fails |
| `LockRecord` | enforced | enforced | enforced | unsupported | unsupported |
| `ACTION_FLUSH` packet | accepted | accepted | accepted | accepted | accepted |

What this settles:

- **The proposal's exclusive hold works on every local file system tested.** `Lock(EXCLUSIVE)`
  followed by `OpenFromLock()` keeps out every other program, including delete and rename, on
  RAM:, FFS, PFS3 and SFS.
- **`MODE_READWRITE` is not portable:** shared on four of the five, exclusive on PFS3. The VFS
  must not rely on it either way.
- **`SetFileSize()` works on all five**, including FFS on 3.1, so Gutmann's "unsupported on OFS
  and FFS" does not hold here (his tests ran on UAE host-directory mounts, which is likely why).
  Rewriting the file as a truncation fallback is only needed for network or third-party file
  systems.
- **Growing a file is not safe to leave to the file system.** PFS3 does not zero the new region,
  and `Seek()` past the end fails everywhere, so the VFS must extend a file itself, by writing
  zeros up to the target offset, before a write beyond the current end. Without this a PFS3
  database could read stale disk contents in a gap.
- **Record locks** exist only on RAM: and FFS. Irrelevant to the library (it takes no record
  locks) and a reason Gutmann's port needed lock files.
- **`ACTION_FLUSH` is accepted everywhere**, but acceptance says nothing about whether the
  reply waits for the data; V40 FFS is documented as replying immediately. Needs the crash test.
- **Not tested:** network file systems (Envoy, SMB), OFS, `PFS3` on OS 3.2's ROM, other handlers.
  Behaviour after the lock holder dies is known from the AmigaDOS model (see below) but not
  measured.

**A dead client leaves its lock-table entries behind.** AmigaOS has no resource tracking:
a killed process does not close its files, and exec does not tell a library that an opener has
gone. Because the *library* owns the DOS handle, a killed client cannot leave the *file* locked;
what it can leave is its SQLite lock state in the in-library table, with a journal on disk. A
design is needed for that (record the owning task in each lock entry, and when a lock request has
waited past its timeout check that the owner still exists, then release its locks so the next
connection rolls back the hot journal). Not yet designed or tested.

## xOpen returning SQLITE_BUSY (measured on the host, 3.55.0)

`phase0/busyopen.c` wraps the default VFS so that opening the main database fails with a chosen
code. `sqlite3_open_v2` returns that code unchanged: `SQLITE_BUSY` gives rc 5 ("database is
locked"), `SQLITE_LOCKED` rc 6, `SQLITE_IOERR_LOCK` rc 10 (reported as "disk I/O error"), and
`SQLITE_CANTOPEN` rc 14. A database handle is still returned and must be closed; using it
returns `SQLITE_MISUSE`. **A busy handler cannot help**: none can be installed before the open
returns, and none was called. So the VFS can report a clean busy from `xOpen`, but any waiting
has to happen inside the VFS itself.

## SQLite porting facts (from the web research agent; read at tag `version-3.55.0`, not by me)

### Consequences for the design

- **Drop the 32-bit-integer build.** `SQLITE_INT64_TYPE` and `SQLITE_32BIT_ROWID` date from one
  2006 check-in, are undocumented and untested; the source shifts by 32 and uses 64-bit literals
  throughout, and the file format's 8-byte integers and varints could not be read. The only field
  report found (2013) was of it not working. With the measured saving at 6%, there is no case.
- **A refused open is `SQLITE_CANTOPEN`, not `SQLITE_BUSY`.** If the exclusive hold is taken in
  `xOpen` and DOS refuses a second opener, busy handlers and timeouts do not fire. The proposal's
  "reports that as the database being busy" needs either `xOpen` returning `SQLITE_BUSY` itself
  (to be tested: does the pager pass it through?) or a shared open with the exclusion in `xLock`.
- **Two connections from one program to one database would also be refused** under a DOS
  exclusive hold, since DOS cannot tell them apart. That is a common pattern (and what
  sqllogictest and many ported programs do). My inference: the in-library lock table is likely
  needed in 1.0 for same-library connections, even if cross-program sharing waits.
- **`xCheckReservedLock` must report 0** in a whole-file scheme, or a journal left by a crash is
  never rolled back. `xAccess` on the journal name must be accurate.
- **Collapsing lock levels is legitimate**: `unix-excl`, `unix-none`, the demo VFS and the
  one-file VFS all do it. `SQLITE_DEFAULT_LOCKING_MODE=1` removes the redundant lock calls and
  would let WAL run without shared memory.
- **`SQLITE_MUTEX_APPDEF` no longer exists** (my probe passed it; it was ignored). Custom mutexes:
  `SQLITE_THREADSAFE=1`, `SQLITE_MUTEX_NOOP=1`, then `sqlite3_config(SQLITE_CONFIG_MUTEX)` before
  initialisation. Twelve static mutexes plus fast and recursive; a `SignalSemaphore` is recursive
  and can serve all of them (inference).
- **Global configuration protects itself.** After `sqlite3_initialize()`, every
  `sqlite3_config()` option except `SQLITE_CONFIG_LOG` and `SQLITE_CONFIG_PCACHE_HDRSZ` already
  returns `SQLITE_MISUSE`. The library only needs to block `CONFIG_LOG` (one global callback) and
  `sqlite3_shutdown()`.
- **Stack is bounded by limits, not by a small-stack option.** `SQLITE_SMALL_STACK` is gone. The
  parser stack grows on the heap since 3.46. The recursive parts are bounded by
  `SQLITE_MAX_EXPR_DEPTH` (default 1000), `SQLITE_MAX_COMPOUND_SELECT` (500) and trigger depth
  (1000). Set these low at compile time; do not use `SQLITE_MAX_EXPR_DEPTH=0` (it removes the
  bound) and leave `SQLITE_USE_ALLOCA` off. No official stack figure exists; the only field report
  is a crash with an 8 KB stack on an STM32.
- **Use `xCurrentTimeInt64`** (VFS version 2) to avoid the double-based time path.
- **Version to track:** 3.55.0 was released 2026-12-07. 3.54.1 fixed a heap overflow on 32-bit
  builds, so 3.54.0 must not be used. Since 3.47 SQLite uses no `long double`; since 3.53 floats
  print to 17 significant digits by default (visible in the smoke test).
- **`<stdint.h>` with `UINT64_C` is required**; C99 is the practical baseline.

### Testing

- **sqllogictest** runner is plain C (`sqllogictest.c`, build with `-DOMIT_ODBC=1`), no Tcl. It
  bundles its own SQLite, to be replaced with ours. Corpus: 622 files, 1.1 GB, 7.2 million
  queries. Git mirror: github.com/gregrahn/sqllogictest.
- **New in 3.55.0:** `sqlite3 --runtests file.sql` runs tests written as plain shell scripts;
  the tree has 26 `test/*.sql` and 5 `test/*.clitest` files. These need only the shell, so they
  are a second free corpus once the shell is built.
- Tcl-free C programs in the SQLite tree: `speedtest1.c` (the timing workload for soft float
  against FPU), `fuzzcheck.c` with 65 MB of fuzz databases, `kvtest.c`.
- Published sizes for comparison: 590 KB on 64-bit ARM at `-Os` (2023). Our 68k figure is in line.

### VFS models

`test_demovfs.c` (minimal, with journal write-buffering that would help on slow file systems),
`memdb.c` (an in-process lock table with read and write counters: the model for the in-library
lock table), `os_kv.c` (its forced option set is a ready-made minimal configuration).

## Still open

- vbcc `long long` maturity and inline-call forms: Phase 2, from the shipped SFD.
- Network file systems (Envoy, SMB): not tested; documented as unsupported for sharing.
- Crash behaviour: what survives a power cut on each file system (Copperline fault injection).
- Dead-client recovery in the lock table: design and test.
- 32-bit build: run it, and time both builds on the same workload.
- Speed of soft float against FPU build.

## Phase 1 (see the proposal for the full account)

Real-AmigaOS results are from Copperline with Kickstart 3.1 and the real handlers; `tools/test-on-amigaos.sh`
and `tools/test-exit-on-amigaos.sh` reproduce them from images built by `research/phase0/fs-matrix.sh`.

- The in-guest suite passes on RAM:, FFS floppy, FFS partition, PFS3 and SFS (74 checks, 0 failures each).
- 550 of 550 sqllogictest scripts identical, stock against ours (host); 110 of 110 of a one-in-five sample on
  the 68k build under volamos.
- DOS requesters block a headless session: a missing `T:`, and an FFS volume left unvalidated by a session
  that ended abruptly ("Volume FFS0 is not validated"). The first is handled in the library (temporary files
  fall back to `RAM:`, probed with requesters off); the second is correct DOS behaviour, avoided in the test
  rig by flushing the volume (ACTION_FLUSH to the handler) and waiting before the program exits.
- `--run` gives programs a 4 KB stack; SQLite needs about 5 KB for ordinary statements. Tests are run with
  `--run-stack 262144`.
- volamos 0.24 differed from real Kickstart on `PathPart()`; fixed in 0.25 (PR #555). volamos still does not
  enforce locks (issue #554).
- **`ACTION_FLUSH` replies differ by file system, and FFS 3.1's cannot be trusted** (measured with `DoPkt()` on
  real Kickstart 3.1, handles from `Open()` and `OpenFromLock()` alike): RAM:, PFS3 and SFS return DOSTRUE
  (-1) with no error every time. FFS (V40) does not set the result, so `DoPkt()` returns leftovers: a
  different non-zero number from program to program (e.g. 2742961 or 685595, with `IoErr()` 4), and, inside
  the test suite in the middle of a transaction, **zero with `IoErr()` 0**. A code review suggested treating
  a zero result as an I/O error; doing so made every commit on FFS fail with `SQLITE_IOERR_FSYNC`, found by
  the in-guest tests on real FFS and then traced by printing the reply. The result is therefore examined only
  on dos.library 43+ (OS 3.2), and ignored before that. As the manual says for versions before V43, FFS
  replies without waiting for the data, so on FFS a flush is an ordering point only.
- **An earlier note here blamed FFS test failures on volumes left unvalidated by abruptly ended sessions.** That
  is a real effect (the "Volume is not validated" requester was seen), but the failures just described were
  not it; freshly formatted images failed the same way. The test scripts still format FFS volumes fresh.
