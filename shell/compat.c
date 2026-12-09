/* Unix functions SQLite's shell.c references that libnix does not provide. */
#include <pwd.h>
#include <string.h>
#include <sys/types.h>

/* The shell uses this only to find a home directory for its history file; none, here. */
struct passwd *getpwuid(uid_t uid){ return 0; }

/* Used for the %H prompt escape. */
int gethostname(char *name, size_t len){
  strncpy(name, "amiga", len);
  if( len ) name[len - 1] = 0;
  return 0;
}
