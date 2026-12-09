/* Phase 0: how does this file system behave for the things the SQLite VFS will rely on?
** Usage: fsprobe [-f] <dir> [logfile]
**   dir      a directory on the volume to test, e.g. RAM: or WORK:tmp
**   logfile  write the report there instead of the console
**   -f       first format the volume with RunProg:Format (the probe's own directory must hold it)
** Prints one line per check: what was tried, what happened, and IoErr() where it failed. */
#include <stdio.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/record.h>
#include <dos/filehandler.h>
#include <dos/dostags.h>

static char path[256], path2[256];

static const char *yesno(int b){ return b ? "yes" : "no"; }
static void line(const char *what, const char *res, LONG err){
  if( err ) printf("%-52s %-28s IoErr=%ld\n", what, res, (long)err); else printf("%-52s %s\n", what, res); }
static void mk(const char *p, const char *text){ BPTR f = Open((STRPTR)p, MODE_NEWFILE); if( f ){ Write(f, (APTR)text, strlen(text)); Close(f); } }

/* Copperline ends the session the moment this program returns, and file systems write lazily, so a
** volume could be left needing validation: the next session then meets a "Volume is not validated"
** requester. Ask the file system to flush, and give it a moment. */
static void settle(const char *path){
  BPTR l = Lock((STRPTR)path, SHARED_LOCK);
  if( l ){
    struct FileLock *fl = (struct FileLock *)BADDR(l);
    if( fl->fl_Task ) DoPkt(fl->fl_Task, ACTION_FLUSH, 0, 0, 0, 0, 0);
    UnLock(l);
  }
  Delay(150);
}

int main(int argc, char **argv){
  BPTR a, b, l, l2, fh, fh2; LONG n, err; char buf[64]; struct FileInfoBlock *fib;
  int doFormat = 0;
  if( argc > 1 && !strcmp(argv[1], "-f") ){ doFormat = 1; argc--; argv++; }
  if( argc < 2 ){ printf("usage: fsprobe [-f] <dir> [logfile]\n"); return 10; }
  if( doFormat ){
    char cmd[200]; BPTR in = Open((STRPTR)"RunProg:yes.txt", MODE_OLDFILE);
    sprintf(cmd, "RunProg:Format DRIVE %s NAME PROBE QUICK NOICONS", argv[1]);
    n = SystemTags((STRPTR)cmd, SYS_Input, in, SYS_Output, Output(), TAG_DONE);
    printf("format: %s -> %ld\n", cmd, (long)n);
    if( in ) Close(in);
  }
  if( argc > 2 && !freopen(argv[2], "w", stdout) ){ printf("cannot open log %s\n", argv[2]); return 10; }
  strcpy(path, argv[1]); AddPart((STRPTR)path, (STRPTR)"fsprobe.dat", sizeof(path));
  strcpy(path2, argv[1]); AddPart((STRPTR)path2, (STRPTR)"fsprobe2.dat", sizeof(path2));
  DeleteFile((STRPTR)path); DeleteFile((STRPTR)path2);
  mk(path, "0123456789abcdef0123456789abcdef"); mk(path2, "other");
  printf("== %s\n", path);
  fib = AllocDosObject(DOS_FIB, 0);

  /* --- open modes and what they exclude --- */
  fh = Open((STRPTR)path, MODE_READWRITE);
  line("Open MODE_READWRITE", fh ? "ok" : "failed", fh ? 0 : IoErr());
  fh2 = Open((STRPTR)path, MODE_READWRITE);
  line("  second Open MODE_READWRITE while first open", fh2 ? "ok (shared)" : "refused", fh2 ? 0 : IoErr());
  if( fh2 ){ Close(fh2); fh2 = 0; }
  l = Lock((STRPTR)path, EXCLUSIVE_LOCK);
  line("  Lock EXCLUSIVE while MODE_READWRITE open", l ? "granted" : "refused", l ? 0 : IoErr());
  if( l ){ UnLock(l); l = 0; }
  l = Lock((STRPTR)path, SHARED_LOCK);
  line("  Lock SHARED while MODE_READWRITE open", l ? "granted" : "refused", l ? 0 : IoErr());
  if( l ){ UnLock(l); l = 0; }
  SetIoErr(0); b = Open((STRPTR)path, MODE_NEWFILE);
  line("  Open MODE_NEWFILE while MODE_READWRITE open", b ? "granted" : "refused", b ? 0 : IoErr());
  if( b ){ Close(b); }
  SetIoErr(0); n = DeleteFile((STRPTR)path);
  line("  DeleteFile while open", n ? "deleted (!)" : "refused", n ? 0 : IoErr());
  Close(fh); fh = 0;
  mk(path, "0123456789abcdef0123456789abcdef");

  /* --- exclusive hold by Lock + OpenFromLock, the scheme the VFS will use --- */
  l = Lock((STRPTR)path, EXCLUSIVE_LOCK);
  line("Lock EXCLUSIVE on idle file", l ? "granted" : "refused", l ? 0 : IoErr());
  if( l ){
    SetIoErr(0); fh = OpenFromLock(l);
    line("  OpenFromLock", fh ? "ok" : "failed", fh ? 0 : IoErr());
    if( fh ){
      Seek(fh, 0, OFFSET_BEGINNING); n = Write(fh, (APTR)"XY", 2);
      line("  write through the handle", n == 2 ? "ok" : "failed", n == 2 ? 0 : IoErr());
      SetIoErr(0); a = Open((STRPTR)path, MODE_OLDFILE);
      line("  other Open MODE_OLDFILE", a ? "granted (!)" : "refused", a ? 0 : IoErr());
      if( a ) Close(a);
      SetIoErr(0); a = Open((STRPTR)path, MODE_READWRITE);
      line("  other Open MODE_READWRITE", a ? "granted (!)" : "refused", a ? 0 : IoErr());
      if( a ) Close(a);
      SetIoErr(0); l2 = Lock((STRPTR)path, SHARED_LOCK);
      line("  other Lock SHARED", l2 ? "granted (!)" : "refused", l2 ? 0 : IoErr());
      if( l2 ) UnLock(l2);
      SetIoErr(0); l2 = Lock((STRPTR)path, EXCLUSIVE_LOCK);
      line("  other Lock EXCLUSIVE", l2 ? "granted (!)" : "refused", l2 ? 0 : IoErr());
      if( l2 ) UnLock(l2);
      SetIoErr(0); n = DeleteFile((STRPTR)path);
      line("  other DeleteFile", n ? "deleted (!)" : "refused", n ? 0 : IoErr());
      SetIoErr(0); n = Rename((STRPTR)path, (STRPTR)path2);
      line("  other Rename over another file", n ? "renamed (!)" : "refused", n ? 0 : IoErr());
      SetIoErr(0); l2 = Lock((STRPTR)path, ACCESS_READ);
      line("  Examine via other lock for size (needs a lock)", l2 ? "lock granted (!)" : "no lock", l2 ? 0 : IoErr());
      if( l2 ) UnLock(l2);
      Close(fh);
    } else UnLock(l);
  }
  mk(path, "0123456789abcdef0123456789abcdef");

  /* --- shared locks block an exclusive request --- */
  l = Lock((STRPTR)path, SHARED_LOCK); l2 = Lock((STRPTR)path, SHARED_LOCK);
  line("Two Lock SHARED", l && l2 ? "both granted" : "refused", l && l2 ? 0 : IoErr());
  if( l2 ) UnLock(l2);
  SetIoErr(0); l2 = Lock((STRPTR)path, EXCLUSIVE_LOCK);
  line("  Lock EXCLUSIVE while one SHARED held", l2 ? "granted (!)" : "refused", l2 ? 0 : IoErr());
  if( l2 ) UnLock(l2);

  /* --- SameLock identity --- */
  if( l ){
    l2 = Lock((STRPTR)path, SHARED_LOCK);
    line("SameLock, same file, two locks", l2 ? (SameLock(l, l2) == LOCK_SAME ? "LOCK_SAME" : "NOT same (!)") : "no lock", 0);
    if( l2 ) UnLock(l2);
    l2 = Lock((STRPTR)path2, SHARED_LOCK);
    if( l2 ){ n = SameLock(l, l2); line("SameLock, two files in one directory", n == LOCK_DIFFERENT ? "LOCK_DIFFERENT" : n == LOCK_SAME_VOLUME ? "LOCK_SAME_VOLUME" : "LOCK_SAME (!)", 0); UnLock(l2); }
    { char *colon = strchr(argv[1], ':');
      if( colon ){ /* a different spelling of the same file: current directory plus a relative name */
        BPTR dir = Lock((STRPTR)argv[1], SHARED_LOCK), old;
        if( dir ){ old = CurrentDir(dir); l2 = Lock((STRPTR)"fsprobe.dat", SHARED_LOCK); CurrentDir(old); UnLock(dir);
          if( l2 ){ line("SameLock, same file via relative path", SameLock(l, l2) == LOCK_SAME ? "LOCK_SAME" : "NOT same (!)", 0); UnLock(l2); } }
      }
    }
    UnLock(l);
  }

  /* --- SetFileSize --- */
  fh = Open((STRPTR)path, MODE_READWRITE);
  if( fh ){
    LONG pos; SetIoErr(0);
    pos = SetFileSize(fh, 10, OFFSET_BEGINNING); err = IoErr();
    ExamineFH(fh, fib);
    sprintf(buf, "returned %ld, size now %ld", (long)pos, (long)fib->fib_Size);
    line("SetFileSize shrink 32 -> 10", buf, (pos < 0 || fib->fib_Size != 10) ? err : 0);
    SetIoErr(0); pos = SetFileSize(fh, 100, OFFSET_BEGINNING); err = IoErr();
    ExamineFH(fh, fib);
    sprintf(buf, "returned %ld, size now %ld", (long)pos, (long)fib->fib_Size);
    line("SetFileSize grow 10 -> 100", buf, (pos < 0 || fib->fib_Size != 100) ? err : 0);
    { UBYTE z[8]; int nz = 0, i; Seek(fh, 50, OFFSET_BEGINNING); n = Read(fh, z, 8);
      for(i = 0; i < n; i++) if( z[i] ) nz++;
      line("  grown region reads as zero", n == 8 ? yesno(nz == 0) : "short read", 0); }
    SetIoErr(0); Seek(fh, 200, OFFSET_BEGINNING); err = IoErr();
    n = Write(fh, (APTR)"Z", 1); ExamineFH(fh, fib);
    sprintf(buf, "Seek %s, write %s, size now %ld", err ? "failed" : "ok", n == 1 ? "ok" : "failed", (long)fib->fib_Size);
    line("Seek beyond end then write 1 byte (file is 100)", buf, n == 1 ? 0 : IoErr());
    Close(fh);
  }

  /* --- record locking --- */
  fh = Open((STRPTR)path, MODE_READWRITE);
  if( fh ){
    SetIoErr(0); n = LockRecord(fh, 0, 1, REC_SHARED_IMMED, 0); err = IoErr();
    line("LockRecord shared", n ? "granted" : "refused/unsupported", n ? 0 : err);
    if( n ){
      fh2 = Open((STRPTR)path, MODE_READWRITE);
      if( fh2 ){ SetIoErr(0); n = LockRecord(fh2, 0, 1, REC_EXCLUSIVE_IMMED, 0);
        line("  second handle LockRecord exclusive over it", n ? "granted (not enforced)" : "refused (enforced)", n ? 0 : IoErr());
        if( n ) UnLockRecord(fh2, 0, 1);
        Close(fh2); }
      UnLockRecord(fh, 0, 1);
    }
    Close(fh);
  }

  /* --- ACTION_FLUSH sent as a packet --- */
  fh = Open((STRPTR)path, MODE_READWRITE);
  if( fh ){
    struct FileHandle *f = (struct FileHandle *)BADDR(fh);
    Write(fh, (APTR)"flush", 5);
    if( f->fh_Type ){ SetIoErr(0); n = DoPkt(f->fh_Type, ACTION_FLUSH, 0, 0, 0, 0, 0); err = IoErr();
      line("ACTION_FLUSH packet to the file system", n ? "accepted" : "refused/unknown", n ? 0 : err); }
    else line("ACTION_FLUSH packet to the file system", "no handler port on this handle", 0);
    Close(fh);
  }

  /* --- free space call, used for sanity on write errors --- */
  { struct InfoData *id = AllocMem(sizeof(struct InfoData), MEMF_PUBLIC|MEMF_CLEAR); BPTR d = Lock((STRPTR)argv[1], SHARED_LOCK);
    if( id && d ){ if( Info(d, id) ) { sprintf(buf, "%ld blocks of %ld bytes, state %ld, type 0x%08lx", (long)id->id_NumBlocks, (long)id->id_BytesPerBlock, (long)id->id_DiskState, (unsigned long)id->id_DiskType);
        line("Info (volume size and state)", buf, 0); } else line("Info", "failed", IoErr()); }
    if( d ) UnLock(d);
    if( id ) FreeMem(id, sizeof(struct InfoData)); }

  DeleteFile((STRPTR)path); DeleteFile((STRPTR)path2);
  FreeDosObject(DOS_FIB, fib);
  fflush(stdout);
  settle(argv[1]);
  return 0;
}
