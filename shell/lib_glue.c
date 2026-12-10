/* What the shell that uses sqlite3.library needs besides the library (shell/lib_shell.h). */
#include <stdio.h>
#include <string.h>
#include "lib_shell.h"

/* SQLite is shared and configured by the library, which refuses every option. The shell sets three
** at every start (and asks with -1 whether SQLite has started, to warn if so): those are refused
** quietly. Any other comes from a command-line option, which is told it had no effect. */
int shell_sqlite3_config(int op, ...)
{
  static int seen;                           /* bits: the start-up calls already made */
  int bit = op==SQLITE_CONFIG_LOG ? 1 : op==SQLITE_CONFIG_URI ? 2 : op==SQLITE_CONFIG_MULTITHREAD ? 4 : 0;
  if( op==-1 ) return SQLITE_ERROR;          /* "not started": no warning at every start */
  if( bit && !(seen & bit) ){ seen |= bit; return SQLITE_MISUSE; }   /* the first of each is the shell's own */
  fprintf(stderr, "sqlite3.library: SQLite's configuration is the library's; option ignored\n");
  return SQLITE_MISUSE;
}

/* The shell is built with SQLITE_UNTESTABLE (Makefile.amiga), which removes .testctrl and .imposter;
** two calls remain, to set trace flags and expire statements, and are not needed. */
int sqlite3_test_control(int op, ...){ (void)op; return 0; }

/* A VFS the shell makes cannot be given to the library: it would stay registered for every program
** after this one exits. Nor can the library's default be changed (-vfs NAME registers one of the
** library's own as the default): it is every program's. The shell makes two: the append VFS
** ("apndvfs"), a static structure, and with --vfstrace the trace VFS, one block from sqlite3_malloc that
** it does not free when this fails; that block is in the library's memory, shared by every program, so
** it is freed here. Anything the library knows by that name is the library's, and is left alone. */
int sqlite3_vfs_register(sqlite3_vfs *pVfs, int makeDflt)
{
  (void)makeDflt;
  if( !pVfs || !pVfs->zName ) return SQLITE_ERROR;
  if( sqlite3_vfs_find(pVfs->zName)==pVfs ){
    fprintf(stderr, "sqlite3.library: the default VFS is the library's; -vfs ignored\n");
  }else if( strcmp(pVfs->zName, "apndvfs")!=0 ){
    fprintf(stderr, "sqlite3.library: VFS \"%s\" not available\n", pVfs->zName);
    sqlite3_free(pVfs);
  }
  return SQLITE_ERROR;
}
int sqlite3_vfs_unregister(sqlite3_vfs *pVfs){ (void)pVfs; return SQLITE_OK; }

/* None are registered (the shell registers its own only in debug and test builds). */
void sqlite3_reset_auto_extension(void){}

/* The shell's own code runs on the caller's stack (SQLite's deep calls go to the library's): libnix
** raises it to this at start-up when the Shell gave less (swapstack.o, linked by Makefile.amiga). */
unsigned long __stack = 32 * 1024;
