/*
** Test launcher for copperline --run. The minimal boot volume has no LIBS: with the libraries under test
** (sqlite3.library). This adds RunProg:libs to LIBS: and then runs the real program(s). The programs do their own
** double arithmetic (src/softfloat.c), so no system math library is needed for them either.
**
**     launcher [--log FILE] <program> [args...] [--then <program> [args...]] ...
**
** --log sends the output of every command to FILE. Commands run one after another in the same
** session; the first that fails ends the chain, and its exit status is the launcher's.
*/
#include <string.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <proto/dos.h>

int main(int argc, char **argv){
  static char cmd[600];
  BPTR l, log = 0;
  int i = 1;
  LONG rc = 0;
  if( argc < 2 ) return 10;
  l = Lock((STRPTR)"RunProg:libs", SHARED_LOCK);
  if( l && !AssignAdd((STRPTR)"LIBS", l) ) UnLock(l);
  if( argc > 3 && !strcmp(argv[1], "--log") ){
    log = Open((STRPTR)argv[2], MODE_NEWFILE);
    i = 3;
  }
  while( i < argc ){
    cmd[0] = 0;
    for( ; i < argc && strcmp(argv[i], "--then"); i++ ){
      if( cmd[0] ) strcat(cmd, " ");
      if( strchr(argv[i], ' ') ){ strcat(cmd, "\""); strcat(cmd, argv[i]); strcat(cmd, "\""); }   /* quoted, as given */
      else strcat(cmd, argv[i]);
    }
    i++;                                          /* skip --then */
    if( !cmd[0] ) continue;
    rc = log ? SystemTags((STRPTR)cmd, SYS_Output, (ULONG)log, TAG_DONE) : SystemTags((STRPTR)cmd, TAG_DONE);
    if( rc ) break;                               /* the first failure ends the chain and is the result */
  }
  if( log ) Close(log);
  return rc < 0 ? 20 : (int)rc;
}
