#include <stdio.h>
#include <string.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>
int main(int argc, char **argv){
  FILE *log;
  static char buf[2048];
  int i;
  if( argc < 2 ) return 10;
  if( !(log = fopen("RunProg:probe.log", "w")) ) return 20;
  ((struct Process *)FindTask(0))->pr_WindowPtr = (APTR)-1;
  for(i=0; i<40; i++){
    BPTR fh = Open((STRPTR)argv[1], MODE_READWRITE);
    LONG w, res, err;
    if( !fh ){ fprintf(log, "%d open failed %ld\n", i, IoErr()); fflush(log); continue; }
    Seek(fh, 0, OFFSET_END);
    memset(buf, i, sizeof buf);
    SetIoErr(0);
    w = Write(fh, buf, sizeof buf); err = IoErr();
    fprintf(log, "%d write %ld (%ld)", i, w, err);
    fprintf(log, " flushing"); fflush(log);
    SetIoErr(0);
    res = DoPkt(((struct FileHandle *)BADDR(fh))->fh_Type, ACTION_FLUSH, 0,0,0,0,0);
    fprintf(log, " flush %ld (%ld)", res, IoErr()); fflush(log);
    SetIoErr(0);
    res = Close(fh);
    fprintf(log, " close %ld (%ld)\n", res, IoErr()); fflush(log);
  }
  fclose(log);
  return 0;
}
