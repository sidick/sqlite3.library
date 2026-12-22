# sqlite3.library

SQLite 3.55.0 as a shared library for AmigaOS 3.x on the 68020 or better.

Every program on the machine shares one copy of SQLite. Programs written for SQLite compile against
its standard C API, unchanged unless they use one of the few things listed under "Differences".
Because every connection goes through one library, it can lock databases between connections and
between programs in memory, which AmigaDOS's whole-file locks cannot do.

The SQLite amalgamation is used exactly as published, unpatched. The Amiga side is a VFS (`src/`) and a
generated library interface.

## What is here

| File | |
|---|---|
| `build/amiga/sqlite3.library` | The library. Goes in `LIBS:`. |
| `build/amiga/sqlite3` | SQLite's own shell, unchanged, using the library: about a third the size of the static one. |
| `build/amiga/sqlite3-static` | The same shell with SQLite linked in. |
| `build/amiga/libsqlite3.a` | A link library: opens `sqlite3.library` at start-up, so a program needs no `OpenLibrary()` of its own. |
| `build/gen/` | The client header `sqlite3.h` and the `inline/` headers it includes (gcc and vbcc), with `proto/`, `clib/` and `lvo/`. |
| `build/gen/sqlite3.doc` | The autodocs: every function's registers, arguments and result, with SQLite's own description. `make autodoc` makes it. |
| `interface/sqlite3.sfd` | The library's interface. Other compilers' stubs and pragmas can be made from it with `sfdc`. |

## Building

You need:
- the [AmigaPorts](https://github.com/AmigaPorts) `m68k-amigaos-gcc` 16.2 cross compiler, by default
  at `/opt/m68k-amigaos-gcc-16.2` (set `TOOLCHAIN` to change it);
- `python3` for the interface generator;
- `curl` and `openssl` to fetch SQLite;
- for the release archive only, LHa for UNIX, or `git`, `autoconf` and `automake` to build it (Homebrew's and
  Ubuntu's `lha` cannot make archives).

The [amiga-dev](https://github.com/sidick/amiga-dev) image has all of these, and volamos.

```sh
tools/fetch-sqlite.sh                                # the pinned amalgamation, hash-checked
make -f Makefile.amiga all build/amiga/libsqlite3.a  # library, shells, link library, test programs, build/gen
make test-host                                       # host tests (more run when the 68k tools and volamos are present)
```

`make dist` makes `build/dist/sqlite3_library.lha` and its Aminet `.readme`. The archive has `Libs/sqlite3.library` and
`C/sqlite3` (both stripped) to copy onto a disk, and under `Developer/` the headers, `libsqlite3.a`, the
autodocs and the SFD.
`make -f Makefile.amiga test-dist` also tests the archive's files: the shell, and a
program built with its headers and link library (needs volamos).

`Makefile` holds the host build and tests. `Makefile.amiga` holds the 68k build.

## Using it

Put this repository's `build/gen` on the include path (made by the build, or alone by `make gen-sfdc`)
and include `sqlite3.h`, then do one of the following:

- **Link `-lsqlite3`.** The library is opened before `main` and closed at exit.
- **Open it yourself.** Define `struct Library *SQLite3Base` and call
  `OpenLibrary("sqlite3.library", 55)`. The version is SQLite's minor number: 55 asks for SQLite 3.55 or later.

[examples/notes.c](examples/notes.c) is a small complete program that does the first. The command in it is for the
release archive; here, use `-Ibuild/gen`, `examples/notes.c` and `-Lbuild/amiga`.

After that, the SQLite API works as usual. 64-bit and double arguments are split into 32-bit halves by
inline wrappers in the header, so the same library serves code built with or without FPU instructions,
and with gcc or vbcc.

### Differences

These are the differences from a static SQLite:

- **Configuration:** SQLite's global state belongs to the library, so `sqlite3_config` options are
  refused at run time.
- **Not exported:**
  - the registrations that would outlive their caller: `sqlite3_vfs_register` and
    `sqlite3_vfs_unregister`, and `sqlite3_auto_extension`, `sqlite3_cancel_auto_extension` and
    `sqlite3_reset_auto_extension`;
  - most deprecated calls, such as `sqlite3_trace`, `sqlite3_profile` and `sqlite3_soft_heap_limit`
    (common ones such as `sqlite3_get_table` stay);
  - `sqlite3_test_control`, and the internal `sqlite3_os_init` and `sqlite3_os_end`;
  - what this build does not compile in, such as sessions and loadable extensions.

  `build/gen/not-exported.txt` lists them all (`interface/excluded.txt` has the reasons for the first three).
- **Stack:** deep calls run on a stack the library provides, so a 4 KB Shell stack is enough. Set its
  size with `ENV:sqlite3/stack`.
- **Floating point:** the library does its own IEEE double arithmetic, and needs no math libraries.
- **Files** stop at 2 GB, since OS 3.x has no 64-bit file calls.

## Durability

`PRAGMA synchronous=EXTRA` on SFS or PFS3 is recommended. In power-cut tests behind a driver that
reports failed writes, those combinations lost no transaction that SQLite had reported committed.

Two setups can lose one:
- **FFS under 3.1** can leave a volume its validator cannot repair.
- **The ROM's `scsi.device`** reports failed writes as done, and goes on doing so after a power cut.
  A commit reported at or after the cut can be lost there: usually one, two in some `FULL` runs. On SFS
  and PFS3 the database stayed consistent.

## Testing

- **Host tests** (`make test-host`):
  - the lock manager;
  - the local time conversion;
  - the VFS;
  - the soft-float arithmetic, bit for bit against the host;
  - with the 68k toolchain and volamos, the same soft-float object built for the 68k, run under volamos;
  - with the 68k toolchain, the interface: a client run through the split entries must match one built
    against upstream's header.

  When the 68k toolchain and volamos are present, `make test-host` also runs the volamos tests below
  (the library, link-library and stack-setting tests need vbcc too; without it only the shell test runs).
  `make test-tsan test-asan` runs the VFS under the sanitizers. `make check-interface` checks the SFD
  against the entry lists.
- **Under [volamos](https://github.com/sidick/volamos):**
  - the library, called from clients built with gcc and with vbcc;
  - the link library;
  - the library's stack-size setting;
  - the shell.
- **Real Kickstart 3.1 in [Copperline](https://github.com/sidick/Copperline)** (`tools/test-*-on-amigaos.sh`):
  - the VFS on RAM:, FFS, PFS3 and SFS;
  - library clients;
  - clients that exit without cleaning up;
  - power cuts (`tools/test-crash-on-amigaos.sh`).

  All but `test-lib-on-amigaos.sh` need the disk images and config that `research/phase0/fs-matrix.sh`
  builds, and use the Kickstart ROM it was given (`ROM`). `test-lib-on-amigaos.sh` takes `ROM` itself.
  Both default to volamos's A1200 3.1 ROM in `~/src/volamos/assets`.
- **On a real Amiga**, by hand: the release archive's library and shell, on an A1200 with Workbench 3.3.
- **sqllogictest** (`tools/fetch-slt.sh`, `tools/slt-*.sh`): results compared with host SQLite.

## Documentation

| | |
|---|---|
| [docs/interface.md](docs/interface.md) | What crosses the library boundary, and how it is generated. |
| [docs/locking.md](docs/locking.md) | How connections and programs share databases. |
| [docs/stack.md](docs/stack.md) | The library's stack, and how to size it. |
| [docs/softfloat.md](docs/softfloat.md) | The library's own double arithmetic. |
| [docs/durability.md](docs/durability.md) | Power-cut tests, results per file system and driver. |
| [sqlite-library-proposal.md](sqlite-library-proposal.md) | The design and plan. |
| [upstream/](upstream/) | Draft bug reports for other people's code (the ROM's `scsi.device`). |

## Licence

This project's own code is under the [MIT licence](LICENSE). SQLite, which the library contains unchanged, is in
the public domain. The binaries also contain small parts of the compiler's run-time libraries: see
[THIRD-PARTY-NOTICES](THIRD-PARTY-NOTICES).
