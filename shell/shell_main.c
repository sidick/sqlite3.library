/*
** Entry point for the statically linked sqlite3 shell. SQLite's own shell.c is compiled with
** main renamed, so that our mutexes and memory can be installed before it starts SQLite.
*/
#include <stdlib.h>
#include "sqlite3.h"
#include "../src/osif.h"
#include "../src/amivfs.h"

extern int sqlite_shell_main(int argc, char **argv);

/* AmigaOS does not close a program's files for it: release the databases, whatever state we are in. */
static void cleanup(void){ amivfs_close_all(); sqlite3_shutdown(); }

int main(int argc, char **argv){
  if( os_config() != SQLITE_OK ) return 20;
  atexit(cleanup);                       /* gives the memory pool back */
  return sqlite_shell_main(argc, argv);
}
