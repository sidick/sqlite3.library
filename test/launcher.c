/*
** Test launcher for copperline --run. The programs under test still use the system's soft-float
** library (until the library carries its own), and the minimal boot volume has no LIBS: with it.
** This adds RunProg:libs to LIBS: and then runs the real program(s). It does no floating point itself.
**
**     launcher [--log FILE] <program> [args...] [--then <program> [args...]] ...
**
** --log sends the output of every command to FILE. Commands run one after another in the same
** session, and the exit status is that of the last.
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
      strcat(cmd, argv[i]);
    }
    i++;                                          /* skip --then */
    if( !cmd[0] ) continue;
    rc = log ? SystemTags((STRPTR)cmd, SYS_Output, (ULONG)log, TAG_DONE) : SystemTags((STRPTR)cmd, TAG_DONE);
  }
  if( log ) Close(log);
  return rc < 0 ? 20 : (int)rc;
}
