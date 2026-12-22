# The library interface

What crosses the boundary between a client program and `sqlite3.library`, and how it is generated.
These choices are permanent once released: a vector, once given out, never changes or moves. The
generator, `tools/genif.py`, applies the rules, so that nobody applies them by hand.

## The rules

1. **Entries take and return only 32-bit values and pointers.** One calling convention then serves
   every compiler, with or without FPU code.
2. **A 64-bit integer or a double argument crosses as two `ULONG`s, high then low.**
   `sqlite3_bind_int64(stmt, i, v)` calls the entry `sqlite3_bind_int64_hl(stmt, i, hi, lo)`.
3. **A 64-bit integer or double result comes back through a `ULONG[2]` (high, low)** that the caller
   passes as the last argument. The entry returns nothing.
   `sqlite3_last_insert_rowid(db)` calls `sqlite3_last_insert_rowid_hl(db, r)`.
4. **Entries that are split this way are named `NAME_hl`.** The client header defines the standard name
   as an inline function that does the splitting, so source written for SQLite compiles unchanged.
   SAS/C, which has no 64-bit type, calls the `_hl` entries itself.
5. **`...` functions are exported in `va_list` form.** `sqlite3_mprintf`, `sqlite3_snprintf` and
   `sqlite3_str_appendf` use upstream's own `sqlite3_vmprintf`, `sqlite3_vsnprintf` and
   `sqlite3_str_vappendf`. The others are named `sqlite3_vconfig`, `sqlite3_db_vconfig`,
   `sqlite3_vlog` and `sqlite3_vtab_vconfig`. The header supplies the `...` spellings as inlines.
   (`va_list` is a pointer to the arguments on the stack for every 68k compiler.)
6. **Callbacks** (the `sqlite3_exec` callback, SQL functions, collations, hooks) are called with the
   standard C stack convention. A client built with a small-data model must make them `__saveds`.
   No callback returns a double.
7. **No structure crosses by value.** The generator stops if one appears.
8. **Data exports** (`sqlite3_version`, `sqlite3_temp_directory`, `sqlite3_data_directory`) cannot be
   vectors. The header maps `sqlite3_version` to `sqlite3_libversion()`; the directories are library
   settings.

## Registers

Assigned in argument order, deterministically: pointers (and function pointers) take `a0`–`a3`, then
anything left takes `d0`–`d7`; integers take `d0`–`d7`, then spare address registers. `a4` and `a5` are
never used, so a client's small-data base and frame pointer are safe. More than twelve arguments stops
the generator. (The largest call, `sqlite3_create_function_v2`, has nine.)

## What is exported

Every public function that this build compiles in, except those in `interface/excluded.txt`, each with
its reason: the deprecated ones, `sqlite3_test_control`, the internal `sqlite3_os_init` and
`sqlite3_os_end`, and the registrations that outlive their
caller (`sqlite3_auto_extension`, `sqlite3_vfs_register`), which can be added later once the dead-client
reaper can undo them. The compiled set comes from the symbols of the 68k `sqlite3.o`, so an upstream
function this configuration omits (sessions, R-Tree, FTS) is not a vector. The list only ever grows.

`sqlite3_shutdown` does nothing and `sqlite3_vconfig` returns `SQLITE_MISUSE`: SQLite's global state
belongs to the library, not to any one client.

## Files

| File | |
|---|---|
| `interface/entries.txt` | The frozen order of the vectors. **Append only.** One name per line. |
| `interface/excluded.txt` | Public functions not exported, with reasons. |
| `interface/sqlite3.sfd` | The contract, generated from the two lists and the header. Shipped. |
| `build/gen/sqlite3.h` | The client header: upstream's, with the declarations of split and `...` functions replaced by inline wrappers. |
| `build/gen/lib_entries.c`, `lib_table.inc` | Library side: one register-argument entry per vector, and the table. |
| `interface/autodoc.txt` | The hand-written part of the autodocs: each function's argument names, purpose, inputs, result and Amiga notes. A function added to the library needs an entry. |
| `build/gen/sqlite3.doc` | The autodocs, made by `tools/genautodoc.py` from that file, the entry list and the comments in `sqlite3.h`. Shipped. |
| `build/gen/inline/` | `sqlite3.h` from `sfdc --mode=macros`, plus `sqlite3_macros.h` (see below). |
| `src/lib_overrides.c` | The hand-written entries: the `va_list` forms that need to read arguments per option, and the two above. |

Compiler-specific files (inlines, pragmas, stubs, `clib`, LVOs) come from the SFD with `sfdc`, so
other compilers and OS4, MorphOS and AROS builds need only the SFD.

The toolchain's `inline/macros.h` lacks some of the call macros sfdc's output uses (`create_function_v2` is `LP9FP4`),
and some of those it has work out the library base after loading the argument registers, so a program whose
`SQLite3Base` is a macro that calls a function would pass garbage. The generator writes its own for every shape
used (`sqlite3_macros.h`), named `SQLITE3_LP...`, and `tools/sfdc-macros.sed` puts those names into sfdc's output.

## Updating for a new SQLite

A daily job (`.github/workflows/sqlite-version.yml`) opens an issue when sqlite.org has a newer version, with the new
values for `SQLITE_VERSION`. `tools/check-sqlite.py` does the same check by hand, and only prints.

1. Put the new values in `SQLITE_VERSION`, and run `tools/fetch-sqlite.sh`.
2. In `src/version.h`, for a new minor version set `LIB_VERSION` to it and `LIB_REVISION` to 0; for a patch release, add
   one to `LIB_REVISION` (see "Versions"). Set `LIB_DATE` for every release.
3. Run `make update-defined` (it needs the cross toolchain) and look at what changed in `interface/defined.txt`. This comes
   before `make gen`, which ignores functions that are not in that file.
4. Run `make gen`, and put each function it lists in `entries.txt` or `excluded.txt`, as below. A new entry needs its text
   in `interface/autodoc.txt`. Then `make update-interface` accepts the new SFD, and `make check-interface` checks it all.
5. Change the versions in `README.md`, `release/` and `interface/autodoc.txt`. `make dist` checks the `.readme`, and the
   number in each `OpenLibrary()`, but not the rest of the text: search for the old version.
6. Run `make test-host` and `make -f Makefile.amiga test-dist`.

`make gen` stops with a list if the header has a function in neither list. `python3 tools/genif.py ... --update`
appends new ones to `entries.txt` (in header order), for a new minor version only: one that appears in a patch
release goes in `excluded.txt` until then. Excluding one is a decision recorded in
`excluded.txt`. Nothing is ever reordered or removed: `make check-interface` fails if the committed SFD
differs from what the lists generate, or if a `SQLITE_DBCONFIG_*` option is neither handled nor refused in `src/lib_overrides.c`.
`interface/defined.txt` (the functions the 68k object contains, committed so host tests need no cross toolchain) is checked against the object by `make check-defined`.

## Tests

`make test-abi` builds one client program (`test/abi_client.c`, standard API only) twice: against
upstream's header and the amalgamation, and against the generated header with every call going through
the library entries with its arguments split into halves. The two transcripts must match. Swapping the
halves of one argument in the generated code makes them differ (checked when it was written).
`make test-abi-68k` compiles the client for the 68k against the sfdc inline stubs.

`make test-abi-volamos` and `tools/test-lib-on-amigaos.sh` run that client, built with **gcc and with vbcc**, against the
real `sqlite3.library`, with a 4 KB caller stack, under volamos and on Kickstart 3.1, and compare the transcript with
the host's. Both give it exactly, so 64-bit values, doubles, callbacks and the two compilers' calling code all agree
with the SFD. (vbcc's own conversion of a double literal can differ in the last place, so the client builds its test
doubles from bit patterns. The toolchain's `vc.config` names the build machine's directories; the Makefile uses a
copy pointing at the toolchain, and vbcc's `-lmieee` needs `mathieeedoubbas` and `mathieeedoubtrans` in `LIBS:`.)

## Using a library function by name

Calls are macros, so `sqlite3_free(p)` is an inline library call. A bare name, as in
`sqlite3_bind_text(stmt, 1, z, -1, sqlite3_free)`, is a real function: link the link library
(`-lsqlite3`, `build/amiga/libsqlite3.a`, below), which defines every call as a small function that loads `SQLite3Base` itself.
SQLite then calls that stub from inside the library, and the stub calls back in; this works because
the stub does not depend on the register state it is called with. `SQLITE_TRANSIENT` and
`SQLITE_STATIC` need nothing.

## Versions

The library's version (`LIB_VERSION` in `src/version.h`) is SQLite's minor number: 55 for SQLite 3.55. A program that
needs SQLite 3.55 or later opens version 55. The build stops if it is not that of the SQLite being compiled.

The revision (`LIB_REVISION`) is the library's own: 0 in the first release on a minor version, and one more in each
release after it, whether for a fix here or for a patch release of SQLite (3.55.1). The library's ID string, and the
shell's `$VER`, have the release's date (`LIB_DATE`) and SQLite's full version, as `Version LIBS:sqlite3.library FULL` shows.

New entries wait for the next minor version, also those this configuration omits today: with only a new revision, a
program could not ask for a library that has them.

## The link library

`make -f Makefile.amiga build/amiga/libsqlite3.a`: for programs that would rather link than open the library
themselves. It is made from the SFD (`sfdc --mode=stubs`, one object per function, so a program links only
what it calls), the client header's wrappers compiled as real functions (`src/stub_wrappers.c`), and an
auto-open (`src/stub_autoopen.c`) that opens `sqlite3.library` before `main` and closes it at exit, at the
point in start-up where libnix opens its own libraries. It asks for the version the link library was made
from and stops the program with a message if only an older library is there. The
version is all that `OpenLibrary()` checks, so entries are added to `interface/entries.txt` only in the first
release on a new SQLite minor version (see "Versions"). (sfdc's `autoopen` entry is not
used: libnix's list opens every library at one version, `__oslibversion`, so it would take an older
`sqlite3.library` without the newer entries, and the program would call through a vector that is not there.)
A program that links it needs no `OpenLibrary()` and no `SQLite3Base` of its own (one that defines its own,
like the boundary client, does not pull the auto-open in), and can pass `sqlite3_free` by name as a destructor.
`test/link_client.c` does that, with a 4 KB stack: under volamos (`make test-abi-volamos`) and on Kickstart 3.1.

## The shell

`build/amiga/sqlite3` is SQLite's own `shell.c`, unchanged, compiled against the client header and linked
with the link library: 313 KB, against 962 KB for the static shell (`build/amiga/sqlite3-static`, which carries
SQLite). `shell.c` calls a few functions the library does not export; `shell/lib_shell.h` (included first)
declares them and `shell/lib_glue.c` gives them the behaviour of a build without them:

- `sqlite3_test_control`: the shell is built with `SQLITE_UNTESTABLE`, which removes `.testctrl` and
  `.imposter`; the two calls left do nothing.
- `sqlite3_vfs_register` refuses, so the shell's own VFSes (the append VFS behind `.archive --append`, and
  `--vfstrace`) are not available: they would stay registered for every program after the shell exits.
- `sqlite3_config` options are refused by the library (SQLite is shared and already started), so the
  command-line options that configure it (`-heap`, `-lookaside`, `-pagecache`, `-memtrace` and so on) have
  no effect, and the shell says so. The shell's start-up check is answered "not started", so that it does not
  warn every time.

Memory the shell allocates through SQLite is the library's. On the paths where the shell leaves with
`exit()` (`.exit N`, `-bail` after an error, out of memory) what it still holds is not freed until the
library is expunged; the static shell gave its whole pool back at exit. The connections it leaves are closed
by the library at `CloseLibrary()`, with their hooks cleared first (`src/lib_track.c`).

The shell's own code runs on the caller's stack, so it asks libnix for 32 KB (`__stack`); SQLite's deep calls
go to the library's stack as for any client. `make test-shell-volamos` runs `test/shell_test.sql` (output
modes, number formatting, dates, JSON, window functions, `.dump`, errors) through it and through the host
shell built with the same options, and requires the same output; `tools/test-lib-on-amigaos.sh` does the same
on Kickstart 3.1.
