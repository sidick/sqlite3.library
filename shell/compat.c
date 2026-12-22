/* Unix functions SQLite's shell.c references that libnix does not provide, and the shells' version string. */
#include <pwd.h>
#include <string.h>
#include <sys/types.h>
#include "sqlite3.h"
#include "version.h"

/* For the Version command. The shell has the version of the library it is released with. */
static const char verString[] __attribute__((used)) = "$VER: sqlite3 " LIB_VERSTRING;

/* The shell uses this only to find a home directory for its history file; none, here. */
struct passwd *getpwuid(uid_t uid){ return 0; }

/* Used for the %H prompt escape. */
int gethostname(char *name, size_t len){
  strncpy(name, "amiga", len);
  if( len ) name[len - 1] = 0;
  return 0;
}
