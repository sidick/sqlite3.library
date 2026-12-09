/*
** Compile-time options for sqlite3.c, pulled in with -DSQLITE_CUSTOM_INCLUDE=amiga_sqlite_config.h
** so the amalgamation itself is used exactly as published. The reasoning behind each choice is in
** research/findings.md and the proposal.
*/
#ifndef AMIGA_SQLITE_CONFIG_H
#define AMIGA_SQLITE_CONFIG_H

/* No Unix or Windows layer: our own VFS, mutexes and memory (src/osif.h, src/os_*.c). */
#define SQLITE_OS_OTHER 1
#define SQLITE_ZERO_MALLOC 1
#define SQLITE_THREADSAFE 1            /* serialised: many tasks share one copy of the code */

#ifdef __m68k__
# define SQLITE_BYTEORDER 4321
#endif

#define SQLITE_OMIT_WAL 1              /* later, on demand */
#define SQLITE_OMIT_LOAD_EXTENSION 1
#define SQLITE_OMIT_SHARED_CACHE 1
#define SQLITE_MAX_MMAP_SIZE 0
#define SQLITE_TEMP_STORE 3

/* SQLite's recursion is bounded by these. Expression depth is 200 because that is what real,
** machine-generated SQL needs: at 50, 12 of 26 sqllogictest scripts fail on long OR chains; at 100, 2;
** at 200, none. The cost is stack, about 300 bytes per level for the worst construct, which is why the
** library runs deep statements on its own 128 KB stack (docs/stack.md). */
#ifndef SQLITE_MAX_EXPR_DEPTH
# define SQLITE_MAX_EXPR_DEPTH 200
#endif
#ifndef SQLITE_MAX_COMPOUND_SELECT
# define SQLITE_MAX_COMPOUND_SELECT 50
#endif
#ifndef SQLITE_JSON_MAX_DEPTH
# define SQLITE_JSON_MAX_DEPTH 50
#endif

#endif
