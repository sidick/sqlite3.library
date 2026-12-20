# sqlite3.library

SQLite 3.55.0 as a shared library for AmigaOS 3.x on the 68020 or better.

Every program on the machine shares one copy of SQLite. Programs written for SQLite compile against
its standard C API without changes. Because every connection goes through one library, it can lock
databases between connections and between programs in memory, which AmigaDOS's whole-file locks
cannot do.

The SQLite amalgamation is used exactly as published, unpatched. The Amiga side is a VFS (`src/`) and a
generated library interface.

## What is here

| Build output (`build/amiga/`) | |
|---|---|
| `sqlite3.library` | The library. Goes in `LIBS:`. |
| `sqlite3` | SQLite's own shell, unchanged, using the library (313 KB). |
| `sqlite3-static` | The same shell with SQLite linked in (962 KB). |
| `libsqlite3.a` | A link library: opens `sqlite3.library` at start-up, so a program needs no `OpenLibrary()` of its own. |
| `gen/sqlite3.h`, `gen/inline/` | The client header and inline calls (under `build/gen/`). |
| `interface/sqlite3.sfd` | The library's interface. Other compilers' stubs and pragmas can be made from it with `sfdc`. |

## Building

You need:
- the [AmigaPorts](https://github.com/AmigaPorts) `m68k-amigaos-gcc` 16.2 cross compiler, by default
  at `/opt/m68k-amigaos-gcc-16.2` (set `TOOLCHAIN` to change it);
- `python3` for the interface generator;
- `curl`, `unzip` and `openssl` to fetch SQLite.

```sh
tools/fetch-sqlite.sh                                # the pinned amalgamation, hash-checked
make -f Makefile.amiga all build/amiga/libsqlite3.a  # library, shells, link library, test programs
make test-host                                       # host tests (more run when the 68k tools and volamos are present)
```

`Makefile` holds the host build and tests. `Makefile.amiga` holds the 68k build.

## Using it

Include the generated `build/gen/sqlite3.h`, then do one of the following:

- **Link `-lsqlite3`.** The library is opened before `main` and closed at exit.
- **Open it yourself.** Define `struct Library *SQLite3Base` and call
  `OpenLibrary("sqlite3.library", 1)`.

After that, the SQLite API works as usual. 64-bit and double arguments are split into 32-bit halves by
inline wrappers in the header, so the same library serves code built with or without FPU instructions,
and with gcc or vbcc.

There are a few differences from a static SQLite:

- **Configuration:** SQLite's global state belongs to the library, so `sqlite3_config` options are
  refused.
- **Not exported yet:** `sqlite3_vfs_register` and `sqlite3_auto_extension`.
- **Stack:** deep calls run on a stack the library provides, so a 4 KB Shell stack is enough. Set its
  size with `ENV:sqlite3/stack`.
- **Floating point:** the library does its own IEEE double arithmetic, and needs no math libraries.
- **Files** stop at 2 GB, since OS 3.x has no 64-bit file calls.

## Durability

`PRAGMA synchronous=EXTRA` on SFS or PFS3 is recommended. In power-cut tests behind a driver that
reports failed writes, those combinations lost no transaction that SQLite had reported committed.

Two setups can lose one:
- **FFS under 3.1** can leave a volume its validator cannot repair.
- **The ROM's `scsi.device`** reports failed writes as done, so the commit in flight at a power cut can
  be lost there. The database itself stays consistent.

## Testing

- **Host tests** (`make test-host`):
  - the lock manager;
  - the VFS, also under TSan and ASan;
  - the soft-float arithmetic, bit for bit against the host;
  - the interface, against upstream's header.
- **Under [volamos](https://github.com/sidick/volamos):**
  - the library, called from clients built with gcc and with vbcc;
  - the link library;
  - the shell.
- **Real Kickstart 3.1 in [Copperline](https://github.com/sidick/Copperline)** (`tools/test-*-on-amigaos.sh`):
  - the VFS on RAM:, FFS, PFS3 and SFS;
  - library clients;
  - clients that exit without cleaning up;
  - power cuts (`tools/test-crash-on-amigaos.sh`).

  These need a Kickstart ROM and the disk images `research/phase0/fs-matrix.sh` builds.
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

SQLite is in the public domain. No licence has yet been chosen for this project's own code.
