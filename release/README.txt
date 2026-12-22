sqlite3.library: SQLite as a shared library for AmigaOS 3.x, 68020 or better

Every program on the machine shares one copy of SQLite, which locks databases
between connections and between programs. SQLITE_VERSION has the SQLite release
in it; its code is exactly as published.

Installing

  Copy Libs/sqlite3.library to LIBS:
  Copy C/sqlite3            to C:      (SQLite's shell; it needs the library)

Then "sqlite3 Work:test.db" opens a database, or makes a new one.

Which file system

  Use SFS or PFS3, with PRAGMA synchronous=EXTRA, if a power cut or a crash
  must not lose data. FFS under Kickstart 3.1 can be left damaged by one, and
  the ROM's scsi.device can lose the last commit. See Docs/durability.md.
  Files stop at 2 GB.

Writing programs

  Put Developer/include on the compiler's include path, include "sqlite3.h",
  and use the SQLite API as usual. The headers work with gcc and vbcc.

  gcc:   link with -noixemul and -lsqlite3 (in Developer/lib). It opens the
         library before main() and closes it at exit.
  Other: define struct Library *SQLite3Base and call
         OpenLibrary("sqlite3.library", 1) first.

  Developer/sfd/sqlite3.sfd describes the interface, for other compilers.
  Docs/interface.md says how the library differs from a static SQLite, and
  Docs/stack.md how to change the size of its stack.

Licence

  MIT, see LICENSE. SQLite is in the public domain. THIRD-PARTY-NOTICES
  covers the compiler's run-time code in the binaries.

  Source: https://github.com/sidick/sqlite3.library
