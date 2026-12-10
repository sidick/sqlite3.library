/* What the shell that uses sqlite3.library needs besides the library (shell/lib_shell.h). */
#include <stdio.h>
#include <string.h>
#include "lib_shell.h"

/* SQLite is shared and configured by the library, which refuses every option. The shell sets three
** at every start (and asks with -1 whether SQLite has started, to warn if so): those are refused
** quietly. Any other comes from a command-line option, which is told it had no effect. */
int shell_sqlite3_config(int op, ...)
{
  if( op==-1 ) return SQLITE_ERROR;          /* "not started": no warning at every start */
  if( op!=SQLITE_CONFIG_LOG && op!=SQLITE_CONFIG_URI && op!=SQLITE_CONFIG_MULTITHREAD ){
    fprintf(stderr, "sqlite3.library: SQLite's configuration is the library's; option ignored\n");
  }
  return SQLITE_MISUSE;
}

/* The shell is built with SQLITE_UNTESTABLE (Makefile.amiga), which removes .testctrl and .imposter;
** two calls remain, to set trace flags and expire statements, and are not needed. */
int sqlite3_test_control(int op, ...){ (void)op; return 0; }

/* A VFS the shell makes cannot be given to the library: it would stay registered for every program
** after this one exits. The shell registers two: the append VFS ("apndvfs"), a static structure, and
** with --vfstrace the trace VFS, one block from sqlite3_malloc that it does not free when this fails;
** that block is in the library's memory, shared by every program, so it is freed here. */
int sqlite3_vfs_register(sqlite3_vfs *pVfs, int makeDflt)
{
  (void)makeDflt;
  if( pVfs && pVfs->zName && strcmp(pVfs->zName, "apndvfs")!=0 ){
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
