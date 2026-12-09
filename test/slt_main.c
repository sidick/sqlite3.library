/* Wrapper for the sqllogictest runner: install our mutexes and memory before it starts SQLite. */
#include "osif.h"
extern int slt_main(int argc, char **argv);
int main(int argc, char **argv){
  if( os_config() ) return 2;
  return slt_main(argc, argv);
}
