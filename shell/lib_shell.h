/* Included first into SQLite's shell.c for the shell that uses sqlite3.library (Makefile.amiga). shell.c
** calls a few functions the library does not export (interface/excluded.txt); shell/lib_glue.c gives
** them the behaviour of a build without them, so the shell's own fallbacks run. */
#include "sqlite3.h"

int sqlite3_test_control(int op, ...);
int sqlite3_vfs_register(sqlite3_vfs *pVfs, int makeDflt);
int sqlite3_vfs_unregister(sqlite3_vfs *pVfs);
void sqlite3_reset_auto_extension(void);

/* SQLite is shared and configured by the library, which refuses every sqlite3_config option. The shell's
** calls go to shell/lib_glue.c, which says so for the options a user asked for, and answers "not started"
** to the shell's check (sqlite3_config(-1)), which would otherwise warn at every start. */
int shell_sqlite3_config(int op, ...);
#define sqlite3_config shell_sqlite3_config
