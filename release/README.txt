sqlite3.library: SQLite as a shared library for AmigaOS 3.x, 68020 or better

Every program on the machine shares one copy of SQLite, which locks databases
between connections and between programs. SQLITE_VERSION has the SQLite release
in it; its code is exactly as published.

Installing

  Copy Libs/sqlite3.library to LIBS:
  Copy C/sqlite3            to C:      (SQLite's shell)

The library needs no other library from disk. The shell needs sqlite3.library,
and opens Workbench's mathieeedoubbas.library and locale.library.

Then "sqlite3 Work:test.db" opens a database, or makes a new one.

Which file system

  Use SFS or PFS3, with PRAGMA synchronous=EXTRA, if a power cut or a crash
  must not lose data. FFS under Kickstart 3.1 can be left damaged by one, and
  the ROM's scsi.device can lose the last commit. See Docs/durability.md.
  Files stop at 2 GB.

Writing programs

  Put Developer/include on the compiler's include path, include <sqlite3.h>
  (or <proto/sqlite3.h>, the same thing), and use the SQLite API as usual. The headers work with gcc and vbcc.

  gcc:   link with -noixemul and -lsqlite3 (in Developer/lib). It opens the
         library before main() and closes it at exit.
  Other: define struct Library *SQLite3Base and call
         OpenLibrary("sqlite3.library", 1) first.

  Developer/sfd/sqlite3.sfd describes the interface, for other compilers.
  Developer/include/lvo has the offsets for assembler.

  Differences from a static SQLite:
  - sqlite3_config() options are refused: the library is shared.
  - These are not in the library, because they would outlive their caller:
      sqlite3_vfs_register, sqlite3_vfs_unregister, sqlite3_auto_extension,
      sqlite3_cancel_auto_extension, sqlite3_reset_auto_extension
  - Nor are these, deprecated or for testing SQLite itself:
      sqlite3_trace and sqlite3_profile (use sqlite3_trace_v2),
      sqlite3_soft_heap_limit (use sqlite3_soft_heap_limit64),
      sqlite3_aggregate_count, sqlite3_expired, sqlite3_transfer_bindings,
      sqlite3_global_recover, sqlite3_thread_cleanup, sqlite3_memory_alarm,
      sqlite3_test_control
  - R-Tree, FTS and sessions are not built in.
  - Deep calls run on a stack the library provides, so 4 KB of your own is
    enough. Docs/stack.md says how to change its size.

  Docs/ comes from the source repository, and the build/, src/, test/, tools/,
  research/ and upstream/ paths in it are to files there.

Licence

  MIT, see LICENSE. SQLite is in the public domain. THIRD-PARTY-NOTICES
  covers the compiler's run-time code in the binaries.

  Source: https://github.com/sidick/sqlite3.library
