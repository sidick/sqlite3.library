/*
** osif on AmigaDOS. What each choice rests on was measured on real Kickstart 3.1 with RAM:, FFS,
** PFS3 and SFS (research/findings.md, "File system behaviour"):
**
**  - A file is held with Lock(EXCLUSIVE_LOCK) then OpenFromLock(). That keeps every other open,
**    lock, delete and rename out on all of them. Open(MODE_READWRITE) is shared on four of the
**    five and exclusive on PFS3, so it is not used.
**  - Seek() past the end of a file fails, so the core never asks for it (it writes zeros first).
**  - SetFileSize() works on all of them, but its result is checked.
**  - ACTION_FLUSH is accepted by all of them.
**  - 2 GB - 1 is the end of the line: there are no 64-bit file calls in dos.library 3.x.
**
** Only exec and dos.library are used, and no C library state, so this can go into a shared
** library unchanged. (The few string functions come from the compiler's runtime.)
*/
#include <string.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "osif.h"

#define MAXFILE 0x7fffffffL

struct OsFile {
  BPTR fh;
  int rw;
  LONG pos;          /* where the handle's file pointer is, or -1 if unknown */
  char *path;        /* kept so a shared hold can be turned into an exclusive one */
  int kept;          /* the file system's flush reply is kept (flush_reply_kept): 1, 0, or -1 not known */
};

struct OsIdent {
  BPTR dir;          /* a shared lock on the containing directory */
  char *leaf;
};

sqlite3_int64 os_max_file(void){ return MAXFILE; }

/* ------------------------------------------------------------------ helpers */

static char *dupstr(const char *z){
  ULONG n = strlen(z) + 1;
  char *p = AllocVec(n, MEMF_PUBLIC);
  if( p ) memcpy(p, z, n);
  return p;
}

static int map_error(LONG err){
  switch( err ){
    case ERROR_OBJECT_NOT_FOUND: case ERROR_DIR_NOT_FOUND: case ERROR_DEVICE_NOT_MOUNTED:
    case ERROR_NOT_A_DOS_DISK: case ERROR_NO_DISK:
      return OS_NOENT;
    case ERROR_OBJECT_IN_USE: return OS_BUSY;
    case ERROR_OBJECT_EXISTS: return OS_EXISTS;
    case ERROR_DISK_FULL: return OS_FULL;
    case ERROR_DISK_WRITE_PROTECTED: case ERROR_WRITE_PROTECTED: case ERROR_DELETE_PROTECTED:
      return OS_RDONLY;
    default: return OS_IO;
  }
}

/* AmigaDOS compares names without regard to case, including the Latin-1 letters. */
static int fold(int c){
  c &= 0xFF;
  if( c >= 'a' && c <= 'z' ) return c - 32;
  if( c >= 0xE0 && c <= 0xFE && c != 0xF7 ) return c - 32;
  return c;
}
static int same_name(const char *a, const char *b){
  while( *a && *b ){
    if( fold((unsigned char)*a) != fold((unsigned char)*b) ) return 0;
    a++; b++;
  }
  return *a == *b;
}

/* Is the volume write protected? */
static int volume_protected(BPTR lock){
  struct InfoData *id = AllocMem(sizeof(*id), MEMF_PUBLIC | MEMF_CLEAR);   /* must be longword aligned */
  int prot = 0;
  if( id ){
    if( Info(lock, id) && id->id_DiskState == ID_WRITE_PROTECTED ) prot = 1;
    FreeMem(id, sizeof(*id));
  }
  return prot;
}

/* ------------------------------------------------------------------ identity */

/* Two names are the same file if their directories are the same (SameLock, which sees through
** assigns and relative paths) and the leaf names match. The file itself cannot be compared: the
** library holds it exclusively, so nothing can get a second lock on it. */
int os_ident_make(const char *zFull, OsIdent **pp){
  OsIdent *id;
  char dir[512];
  const STRPTR leaf = FilePart((STRPTR)zFull);
  ULONG n = leaf - (STRPTR)zFull;
  if( n >= sizeof(dir) ) return OS_IO;
  memcpy(dir, zFull, n);
  /* The directory is everything before the leaf, less one trailing '/'. PathPart() would give the
  ** same answer but is not needed (older volamos returned a different offset for names like "W:file"). */
  if( n > 1 && dir[n-1] == '/' && dir[n-2] != '/' && dir[n-2] != ':' ) n--;
  dir[n] = 0;
  id = AllocVec(sizeof(*id), MEMF_PUBLIC | MEMF_CLEAR);
  if( !id ) return OS_IO;
  id->dir = Lock((STRPTR)dir, SHARED_LOCK);
  if( !id->dir ){
    LONG err = IoErr();
    FreeVec(id);
    return map_error(err) == OS_NOENT ? OS_NOENT : OS_IO;
  }
  id->leaf = dupstr((const char*)leaf);
  if( !id->leaf ){ UnLock(id->dir); FreeVec(id); return OS_IO; }
  *pp = id;
  return OS_OK;
}

int os_ident_same(const OsIdent *a, const OsIdent *b){
  return same_name(a->leaf, b->leaf) && SameLock(a->dir, b->dir) == LOCK_SAME;
}

void os_ident_free(OsIdent *p){
  UnLock(p->dir);
  FreeVec(p->leaf);
  FreeVec(p);
}

/* ------------------------------------------------------------------ files */

/* Whether a file system's ACTION_FLUSH reply can be believed: 1, 0, or -1 for "ask again later". FFS
** before V43 (Kickstart 3.1) never sets it, so it is junk, including zero; every other file system's, and
** FFS's from V43, is kept. The decision goes by dos.library's version, so an FFS 43 or later loaded from
** disk on a 3.1 ROM is still taken as FFS 40: its replies are ignored, the safe side. On dos.library 40
** the disk type says which file system it is: DOS\0 to DOS\7 are the ROM's OFS and FFS. A handler that
** does not know the packet is not believed, for good. Any other failure to answer, no disk, a busy,
** unreadable or non-DOS one (FFS reports those too) says nothing yet: not believed this time, asked
** again next time. */
#ifndef ID_BUSY
#define ID_BUSY 0x42555359L                    /* 'BUSY', from later NDKs */
#endif
static int flush_reply_kept(struct MsgPort *port){
  struct InfoData *id;
  ULONG type = 0;
  LONG ok, err;
  if( ((struct Library *)DOSBase)->lib_Version >= 43 ) return 1;
  if( !port || !(id = AllocVec(sizeof(*id), MEMF_PUBLIC | MEMF_CLEAR)) ) return -1;
  ok = DoPkt(port, ACTION_DISK_INFO, MKBADDR(id), 0, 0, 0, 0);
  err = IoErr();
  if( ok ) type = id->id_DiskType;
  FreeVec(id);
  if( !ok && err == ERROR_ACTION_NOT_KNOWN ) return 0;
  if( type == 0 || type == (ULONG)ID_NO_DISK_PRESENT || type == ID_UNREADABLE_DISK
      || type == ID_NOT_REALLY_DOS || type == ID_KICKSTART_DISK || type == ID_BUSY ) return -1;
  return (type & 0xFFFFFF00) != ID_DOS_DISK;
}

/* Ask the file system on port to write out what it holds. A refusal is an I/O error, except "packet
** not known", when the reply is kept. *kept is flush_reply_kept's answer, asked for if not known yet. */
static int flush_port(struct MsgPort *port, int *kept){
  LONG res;
  if( *kept < 0 ) *kept = flush_reply_kept(port);
  SetIoErr(0);
  res = DoPkt(port, ACTION_FLUSH, 0, 0, 0, 0, 0);
  return *kept > 0 && !res && IoErr() != ERROR_ACTION_NOT_KNOWN ? OS_IO : OS_OK;
}

int os_open(const char *zFull, int rw, int create, int excl, OsFile **pp, sqlite3_int64 *pSize){
  BPTR lock, fh = 0;
  struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
  OsFile *f;
  LONG size = 0, err;
  int rc = OS_OK;

  if( !fib ) return OS_IO;
  lock = Lock((STRPTR)zFull, rw ? EXCLUSIVE_LOCK : SHARED_LOCK);
  if( lock ){
    if( create && excl ){ rc = OS_EXISTS; }
    else if( !Examine(lock, fib) || fib->fib_DirEntryType > 0 ){ rc = OS_IO; }   /* a directory */
    else if( rw && ((fib->fib_Protection & FIBF_WRITE) || volume_protected(lock)) ){ rc = OS_RDONLY; }
    else{
      size = fib->fib_Size;
      fh = OpenFromLock(lock);                       /* takes the lock over on success */
      if( fh ) lock = 0; else rc = map_error(IoErr());
    }
    if( lock ) UnLock(lock);
  }else{
    err = IoErr();
    if( err == ERROR_OBJECT_NOT_FOUND && create && rw ){
      /* MODE_NEWFILE creates the file and holds it exclusively. It would also empty an existing
      ** file, and AmigaDOS has no exclusive-create, so a file that appears between the Lock above
      ** and here is lost; only another program can do that. */
      fh = Open((STRPTR)zFull, MODE_NEWFILE);
      if( !fh ) rc = map_error(IoErr());
    }else{
      rc = map_error(err);
    }
  }
  FreeDosObject(DOS_FIB, fib);
  if( rc != OS_OK ) return rc;

  f = AllocVec(sizeof(*f), MEMF_PUBLIC | MEMF_CLEAR);
  if( f ) f->path = dupstr(zFull);
  if( !f || !f->path ){
    if( f ) FreeVec(f);
    Close(fh);
    return OS_IO;
  }
  f->fh = fh;
  f->rw = rw;
  f->pos = 0;
  f->kept = -1;                                      /* asked at the first sync: most files never are */
  *pp = f;
  *pSize = size;
  return OS_OK;
}

/* A failed upgrade (os_reopen_rw) can leave the handle gone: another program took the file in the moment
** it was unheld, and then still had it when we tried to get our hold back. Every call below first tries
** to get the hold again, so the file recovers once that program lets go. Returns non-zero if it cannot. */
static int revive(OsFile *f){
  BPTR lock, fh;
  if( f->fh ) return 0;
  lock = Lock((STRPTR)f->path, f->rw ? EXCLUSIVE_LOCK : SHARED_LOCK);
  if( !lock ) return 1;
  fh = OpenFromLock(lock);
  if( !fh ){ UnLock(lock); return 1; }
  f->fh = fh;
  f->pos = 0;
  return 0;
}

int os_filesize(OsFile *f, sqlite3_int64 *pSize){
  struct FileInfoBlock *fib;
  int rc = OS_IO;
  if( revive(f) ) return OS_IO;
  fib = AllocDosObject(DOS_FIB, 0);
  if( fib ){
    if( ExamineFH(f->fh, fib) ){ *pSize = fib->fib_Size; rc = OS_OK; }
    FreeDosObject(DOS_FIB, fib);
  }
  return rc;
}

int os_reopen_rw(OsFile *f, sqlite3_int64 *pSize){
  BPTR lock, fh;
  struct FileInfoBlock *fib;
  int rc = OS_OK;

  /* Our shared hold has to go before an exclusive one can be taken. For a moment the file is
  ** unheld: if another program grabs it, we report busy and take the shared hold back. If even that
  ** fails the handle stays 0 and the file is unusable (every call below checks). */
  if( f->fh ) Close(f->fh);                          /* the handle may already be gone from an earlier failure */
  f->fh = 0;
  f->pos = -1;
  lock = Lock((STRPTR)f->path, EXCLUSIVE_LOCK);
  if( lock ){
    fib = AllocDosObject(DOS_FIB, 0);
    if( !fib || !Examine(lock, fib) ){
      rc = OS_IO;
    }else if( (fib->fib_Protection & FIBF_WRITE) || volume_protected(lock) ){
      rc = OS_RDONLY;
    }
    if( rc == OS_OK ){
      *pSize = fib->fib_Size;                        /* the size now: the file was unheld a moment ago */
      fh = OpenFromLock(lock);
      if( fh ){ FreeDosObject(DOS_FIB, fib); f->fh = fh; f->rw = 1; f->pos = 0; return OS_OK; }
      rc = map_error(IoErr());
    }
    if( fib ) FreeDosObject(DOS_FIB, fib);
    UnLock(lock);
  }else{
    rc = map_error(IoErr());
  }
  f->fh = Open((STRPTR)f->path, MODE_OLDFILE);       /* back to the shared hold */
  f->pos = 0;
  if( !f->fh ) return OS_IO;
  os_filesize(f, pSize);          /* best effort: the caller re-reads the size after any failure, and the
                                  ** reason for the failure (busy, write protected) must not be lost */
  return rc;
}

static int seek_to(OsFile *f, sqlite3_int64 off){
  if( revive(f) ) return OS_IO;
  if( f->pos != (LONG)off ){
    if( Seek(f->fh, (LONG)off, OFFSET_BEGINNING) < 0 ){ f->pos = -1; return OS_IO; }
    f->pos = (LONG)off;
  }
  return OS_OK;
}

int os_read(OsFile *f, void *buf, int n, sqlite3_int64 off, int *pGot){
  LONG got;
  int rc = seek_to(f, off);
  if( rc ) return rc;
  got = Read(f->fh, buf, n);
  if( got < 0 ){ f->pos = -1; return OS_IO; }
  f->pos += got;
  *pGot = (int)got;
  return OS_OK;
}

int os_write(OsFile *f, const void *buf, int n, sqlite3_int64 off){
  LONG put;
  int rc;
  if( off + n > MAXFILE ) return OS_FULL;
  rc = seek_to(f, off);
  if( rc ) return rc;
  put = Write(f->fh, (APTR)buf, n);
  if( put != n ){
    LONG err = IoErr();
    f->pos = -1;                                    /* a short write leaves the position unknown */
    return err == ERROR_DISK_FULL ? OS_FULL : map_error(err) == OS_RDONLY ? OS_RDONLY : OS_IO;
  }
  f->pos += n;
  return OS_OK;
}

int os_truncate(OsFile *f, sqlite3_int64 size){
  sqlite3_int64 now;
  LONG r;
  if( revive(f) ) return OS_IO;
  f->pos = -1;
  SetIoErr(0);
  r = SetFileSize(f->fh, (LONG)size, OFFSET_BEGINNING);
  if( r < 0 || IoErr() == ERROR_ACTION_NOT_KNOWN ) return OS_IO;
  /* Some handlers that do not implement it still report success, so look at the result. */
  return (os_filesize(f, &now) == OS_OK && now == size) ? OS_OK : OS_IO;
}

/* dos.library's Flush() only empties the handle's own buffer. The file system flushes when it is
** sent ACTION_FLUSH. All five file systems tested accept it; FFS before V43 returns before the data
** is written, so there it is an ordering point rather than a guarantee.
**
** Whether the reply can be believed is another matter. FFS in Kickstart 3.1 does not set the result at
** all: DoPkt() hands back whatever was there, which was a different non-zero number from one program to
** the next, and, in the middle of a transaction, zero with no error (measured on real Kickstart 3.1; see
** research/findings.md). Treating that as a refusal made every commit on FFS fail. So the result is
** examined only on dos.library 43 and later (OS 3.2), where FFS replies properly, and then a refusal is an
** I/O error unless it is "packet not known", which a handler lacking the packet cannot do better than. */
int os_sync(OsFile *f, int full){
  struct FileHandle *fh;
  if( revive(f) ) return OS_IO;
  fh = (struct FileHandle *)BADDR(f->fh);
  if( fh && fh->fh_Type ) return flush_port(fh->fh_Type, &f->kept);
  return OS_OK;
}

int os_close(OsFile *f){
  if( f->fh ) Close(f->fh);
  FreeVec(f->path);
  FreeVec(f);
  return OS_OK;
}

/* ------------------------------------------------------------------ names and files by name */

int os_delete(const char *zFull){
  if( DeleteFile((STRPTR)zFull) ) return OS_OK;
  return map_error(IoErr());
}

/* AmigaDOS has no per-directory sync: ACTION_FLUSH asks the file system that holds the directory to
** write out everything it has (FFS, PFS3 and SFS take it handler-wide, as os_sync's does). The handler
** is the one holding a lock on the directory, so under a multi-directory assign it is the right
** volume's. Failing to lock the directory is an I/O error whatever the reason (volume gone, disk
** failing): the flush was not made, and SQLite reports the commit's durability as in doubt. */
int os_sync_dir(const char *zFull){
  char *dir = dupstr(zFull);
  BPTR l;
  int rc = OS_IO, kept = -1;
  if( !dir ) return OS_IO;
  *PathPart((STRPTR)dir) = 0;
  if( (l = Lock((STRPTR)dir, SHARED_LOCK)) ){
    rc = flush_port(((struct FileLock *)BADDR(l))->fl_Task, &kept);
    UnLock(l);
  }
  FreeVec(dir);
  return rc;
}

int os_exists(const char *zFull, int *pExists){
  BPTR lock = Lock((STRPTR)zFull, SHARED_LOCK);
  if( lock ){ UnLock(lock); *pExists = 1; return OS_OK; }
  *pExists = IoErr() == ERROR_OBJECT_IN_USE;         /* held by someone, so it is there */
  return OS_OK;
}

int os_writable(const char *zFull, int *pWritable){
  BPTR lock = Lock((STRPTR)zFull, SHARED_LOCK);
  *pWritable = 1;
  if( lock ){
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
    if( fib ){
      if( Examine(lock, fib) && (fib->fib_Protection & FIBF_WRITE) ) *pWritable = 0;
      FreeDosObject(DOS_FIB, fib);
    }
    if( *pWritable && volume_protected(lock) ) *pWritable = 0;
    UnLock(lock);
  }
  return OS_OK;
}

int os_fullpath(const char *zName, int nOut, char *zOut){
  if( strchr(zName, ':') ){                          /* already has a volume or assign */
    if( (int)strlen(zName) >= nOut ) return OS_IO;
    strcpy(zOut, zName);
    return OS_OK;
  }
  { struct Process *me = (struct Process *)FindTask(0);
    BPTR cur = me->pr_CurrentDir;
    if( !cur || !NameFromLock(cur, (STRPTR)zOut, nOut) ) strcpy(zOut, "SYS:");
    if( !AddPart((STRPTR)zOut, (STRPTR)zName, nOut) ) return OS_IO; }
  return OS_OK;
}

/* Asking about a volume that is not there makes DOS put up a "please insert volume" requester that
** nobody may be there to answer. These turn requesters off for the calling process (pr_WindowPtr of
** -1) and back. A plain task has no pr_WindowPtr: nothing is touched, and 0 is returned. */
void *os_requesters_off(void){
  struct Process *me = (struct Process *)FindTask(0);
  void *old;
  if( me->pr_Task.tc_Node.ln_Type!=NT_PROCESS ) return 0;
  old = me->pr_WindowPtr;
  me->pr_WindowPtr = (APTR)-1;
  return old;
}
void os_requesters_on(void *old){
  struct Process *me = (struct Process *)FindTask(0);
  if( me->pr_Task.tc_Node.ln_Type==NT_PROCESS ) me->pr_WindowPtr = old;
}

/* Where temporary files go: T: if it exists, else RAM:. */
static const char *temp_dir(void){
  static const char *dir;
  if( !dir ){
    void *old = os_requesters_off();
    BPTR l = Lock((STRPTR)"T:", SHARED_LOCK);
    os_requesters_on(old);
    if( l ){ UnLock(l); dir = "T:"; } else dir = "RAM:";
  }
  return dir;
}

int os_tempname(int nOut, char *zOut){
  static ULONG counter;
  static const char hex[] = "0123456789abcdef";
  ULONG task = (ULONG)FindTask(0), n, i;
  const char *d = temp_dir();
  char *p = zOut;
  if( nOut < 40 ) return OS_IO;
  Forbid(); n = counter++; Permit();
  strcpy(p, d); p += strlen(d);
  strcpy(p, "sqlite_"); p += 7;
  for(i = 0; i < 8; i++) *p++ = hex[(task >> (28 - 4 * i)) & 15];
  *p++ = '_';
  for(i = 0; i < 8; i++) *p++ = hex[(n >> (28 - 4 * i)) & 15];
  *p = 0;
  return OS_OK;
}

/* ------------------------------------------------------------------ time, sleep, randomness */

void os_sleep_ms(int ms){
  ULONG ticks = ((ULONG)ms * 50 + 999) / 1000;       /* the tick is 1/50 s */
  Delay(ticks ? ticks : 1);
}

/* Julian day 2443509.5 is 1978-01-01 00:00, AmigaDOS's epoch. AmigaDOS has no time zone, so the
** clock is taken as UTC, which makes datetime('now') the local time shown on the machine. */
sqlite3_int64 os_time_ms(void){
  struct DateStamp ds;
  sqlite3_int64 ms;
  DateStamp(&ds);
  ms = (sqlite3_int64)2443509 * 86400000 + 43200000;
  ms += (sqlite3_int64)ds.ds_Days * 86400000;
  ms += (sqlite3_int64)ds.ds_Minute * 60000;
  ms += (sqlite3_int64)ds.ds_Tick * 20;
  return ms;
}

void os_random(int n, unsigned char *z){
  static ULONG counter;
  struct DateStamp ds;
  ULONG x, c;
  DateStamp(&ds);
  Forbid(); c = ++counter; Permit();                  /* tasks must not read the same count */
  /* SQLite uses this once, to seed its own generator, so it only has to differ between runs and between
  ** tasks. The clock ticks at 50 Hz, so add what changes faster: the task switch and idle counts. */
  x = (ULONG)ds.ds_Days * 2654435761UL ^ (ULONG)ds.ds_Minute * 40503UL ^ (ULONG)ds.ds_Tick * 69069UL
      ^ (ULONG)FindTask(0) ^ (c * 2246822519UL)
      ^ (ULONG)SysBase->DispCount * 3266489917UL ^ (ULONG)SysBase->IdleCount * 668265263UL
      ^ (ULONG)SysBase->Elapsed * 374761393UL;
  if( x == 0 ) x = 0x9E3779B9UL;                      /* xorshift never leaves zero */
  while( n-- > 0 ){
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;           /* xorshift32 */
    *z++ = (unsigned char)(x >> 11);
  }
}
