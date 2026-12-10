/*
** amivfs: the SQLite VFS for the Amiga library. Platform independent; see osif.h and
** docs/locking.md.
**
** Every distinct file is opened once, however many connections use it, and the connections
** share that one handle. That is what lets the library hold each file exclusively against the
** rest of the system while still giving several connections their own SQLite lock states
** (through lockmgr). The shared handle also means the library is the only writer, so it can
** cache each file's size and extend files itself with zeros.
*/
#include <string.h>
#include "sqlite3.h"
#include "osif.h"
#include "lockmgr.h"
#include "amivfs.h"

#ifdef AMIVFS_TRACE            /* debugging aid: one line per VFS call, to stdout */
# include <stdio.h>
# define TR(...) do{ printf("<"); printf(__VA_ARGS__); printf(">"); fflush(stdout); }while(0)
#else
# define TR(...) do{}while(0)
#endif

#define MAXPATH    512
#define SECTORSIZE 512

typedef struct Entry Entry;
typedef struct AmiFile AmiFile;

/* One per distinct open file. */
struct Entry {
  Entry *next;
  OsIdent *id;             /* NULL for anonymous temporary files, which are never shared */
  OsFile *f;
  sqlite3_int64 size;      /* cached: we are the only writer. Used under io; the I/O methods start with
                           ** io_enter(), which first re-reads it if it is stale. */
  int refs;                /* connections using it */
  int rw;                  /* held exclusively (else shared, read-only) */
  int dead;                /* released by amivfs_close_all(); I/O on it fails, closing it just frees it */
  int stale;               /* the cached size may be wrong: re-read it before the next use */
  sqlite3_mutex *io;       /* one handle has one file position: reads and writes take turns */
  LmDb lm;                 /* SQLite lock states of the connections on this file */
};

struct AmiFile {
  sqlite3_file base;       /* must be first */
  Entry *e;
  LmConn lc;
  char *zDelete;           /* delete this file on close */
};

static Entry *gEntries;                  /* guarded by the static VFS mutex */
static int gNumEntries;
static void (*gReap)(void);

static sqlite3_mutex *table_mutex(void){ return sqlite3_mutex_alloc(SQLITE_MUTEX_STATIC_VFS1); }

static const char gZeros[4096];

static Entry *find_entry(const OsIdent *id){
  Entry *e;
  for(e = gEntries; e; e = e->next){
    if( e->id && os_ident_same(e->id, id) ) return e;
  }
  return 0;
}

/* The cached size may be wrong after a failed I/O call (a write can fail after growing the file part
** way) or while the file was unheld during an upgrade. Such a call marks it stale; the next call to start
** re-reads it from the file system (io_enter). If the file system cannot say, that call fails and the one
** after tries again. */
static void mark_stale(Entry *e){ e->stale = 1; }

/* Start of every I/O method. Takes the file's I/O mutex and returns 0 with it held, or releases it and
** returns non-zero if the file has been released by amivfs_close_all() (checked here, under the mutex, or
** a call could pass the check and then find the file gone) or its size cannot be made trustworthy. */
static int io_enter(Entry *e){
  sqlite3_mutex_enter(e->io);
  if( !e->dead ){
    sqlite3_int64 sz;
    if( !e->stale ) return 0;
    if( os_filesize(e->f, &sz) == OS_OK ){
      e->size = sz;
      e->stale = 0;
      return 0;
    }
  }
  sqlite3_mutex_leave(e->io);
  return 1;
}

/* Write zeros over [from, to). The caller holds e->io. Keeps e->size current as it goes. */
static int fill_zeros(Entry *e, sqlite3_int64 from, sqlite3_int64 to){
  while( from < to ){
    sqlite3_int64 left = to - from;
    int n = left > (sqlite3_int64)sizeof(gZeros) ? (int)sizeof(gZeros) : (int)left;
    int rc = os_write(e->f, gZeros, n, from);
    if( rc ){ mark_stale(e); return rc; }
    from += n;
    e->size = from;
  }
  return OS_OK;
}

/* ------------------------------------------------------------------ file methods */

static int amiClose(sqlite3_file *id){
  AmiFile *p = (AmiFile*)id;
  Entry *e = p->e;
  sqlite3_mutex *g = table_mutex();
  if( !e ) return SQLITE_OK;
  sqlite3_mutex_enter(g);
  lm_unlock(&p->lc, LM_NONE);
  if( --e->refs == 0 ){
    if( !e->dead ){
      Entry **pp = &gEntries;
      while( *pp != e ) pp = &(*pp)->next;
      *pp = e->next;
      gNumEntries--;
      /* Closed under the table mutex so a racing open of the same name cannot see the file still
      ** held and report it busy. */
      os_close(e->f);
    }
    sqlite3_mutex_leave(g);
    if( e->id ) os_ident_free(e->id);              /* a released entry already gave this up */
    sqlite3_mutex_free(e->io);
    sqlite3_free(e);
  }else{
    sqlite3_mutex_leave(g);
  }
  if( p->zDelete ){
    os_delete(p->zDelete);
    sqlite3_free(p->zDelete);
    p->zDelete = 0;
  }
  p->e = 0;
  return SQLITE_OK;
}

static int amiRead(sqlite3_file *id, void *buf, int amt, sqlite3_int64 off){
  Entry *e = ((AmiFile*)id)->e;
  int got = 0, rc = OS_OK;
  if( io_enter(e) ) return SQLITE_IOERR_READ;
  if( off < e->size ){
    sqlite3_int64 avail = e->size - off;
    rc = os_read(e->f, buf, avail < amt ? (int)avail : amt, off, &got);
    if( rc ) mark_stale(e);
  }
  sqlite3_mutex_leave(e->io);
  if( rc ) return SQLITE_IOERR_READ;
  if( got < amt ){
    memset((char*)buf + got, 0, amt - got);
    return SQLITE_IOERR_SHORT_READ;
  }
  return SQLITE_OK;
}

static int amiWrite(sqlite3_file *id, const void *buf, int amt, sqlite3_int64 off){
  Entry *e = ((AmiFile*)id)->e;
  int rc = OS_OK;
  if( off + amt > os_max_file() ) return SQLITE_FULL;
  if( io_enter(e) ) return SQLITE_IOERR_WRITE;
  /* Seeking past the end fails on AmigaOS and some file systems leave a grown file's new
  ** space uninitialised, so a gap is filled with zeros explicitly. */
  if( off > e->size ) rc = fill_zeros(e, e->size, off);
  if( rc == OS_OK ){
    rc = os_write(e->f, buf, amt, off);
    if( rc ) mark_stale(e);                     /* a short write may still have grown the file */
  }
  if( rc == OS_OK && off + amt > e->size ) e->size = off + amt;
  sqlite3_mutex_leave(e->io);
  if( rc == OS_FULL ) return SQLITE_FULL;
  return rc ? SQLITE_IOERR_WRITE : SQLITE_OK;
}

static int amiTruncate(sqlite3_file *id, sqlite3_int64 size){
  Entry *e = ((AmiFile*)id)->e;
  int rc = OS_OK;
  if( io_enter(e) ) return SQLITE_IOERR_TRUNCATE;
  if( size < e->size ){
    rc = os_truncate(e->f, size);
    if( rc == OS_OK ) e->size = size; else mark_stale(e);
  }else if( size > e->size ){
    rc = fill_zeros(e, e->size, size);
  }
  sqlite3_mutex_leave(e->io);
  if( rc == OS_FULL ) return SQLITE_FULL;
  return rc ? SQLITE_IOERR_TRUNCATE : SQLITE_OK;
}

static int amiSync(sqlite3_file *id, int flags){
  Entry *e = ((AmiFile*)id)->e;
  int rc = OS_OK;
  sqlite3_mutex_enter(e->io);
  if( e->dead ){ sqlite3_mutex_leave(e->io); return SQLITE_IOERR_FSYNC; }
  if( e->rw ) rc = os_sync(e->f, (flags & 0x0F) == SQLITE_SYNC_FULL);
  sqlite3_mutex_leave(e->io);
  return rc ? SQLITE_IOERR_FSYNC : SQLITE_OK;
}

static int amiFileSize(sqlite3_file *id, sqlite3_int64 *pSize){
  Entry *e = ((AmiFile*)id)->e;
  if( io_enter(e) ) return SQLITE_IOERR_FSTAT;
  *pSize = e->size;
  sqlite3_mutex_leave(e->io);
  return SQLITE_OK;
}

static int amiLock(sqlite3_file *id, int level){
  TR("lock %d", level);
  AmiFile *p = (AmiFile*)id;
  int tried = 0, rc;
  for(;;){
    sqlite3_mutex *g = table_mutex();
    sqlite3_mutex_enter(g);
    rc = lm_lock(&p->lc, level);
    sqlite3_mutex_leave(g);
    if( rc == LM_OK ) return SQLITE_OK;
    /* Busy. Before giving up, let the library clear out connections whose client has gone. */
    if( tried || !gReap ) return SQLITE_BUSY;
    tried = 1;
    gReap();
  }
}

static int amiUnlock(sqlite3_file *id, int level){
  TR("unlock %d", level);
  AmiFile *p = (AmiFile*)id;
  sqlite3_mutex *g = table_mutex();
  sqlite3_mutex_enter(g);
  lm_unlock(&p->lc, level);
  sqlite3_mutex_leave(g);
  return SQLITE_OK;
}

static int amiCheckReservedLock(sqlite3_file *id, int *pResOut){
  AmiFile *p = (AmiFile*)id;
  sqlite3_mutex *g = table_mutex();
  sqlite3_mutex_enter(g);
  *pResOut = lm_reserved(&p->e->lm);
  sqlite3_mutex_leave(g);
  return SQLITE_OK;
}

static int amiFileControl(sqlite3_file *id, int op, void *pArg){
  return SQLITE_NOTFOUND;
}

static int amiSectorSize(sqlite3_file *id){ return SECTORSIZE; }
static int amiDeviceCharacteristics(sqlite3_file *id){ return 0; }

static const sqlite3_io_methods gIoMethods = {
  1,
  amiClose, amiRead, amiWrite, amiTruncate, amiSync, amiFileSize,
  amiLock, amiUnlock, amiCheckReservedLock, amiFileControl,
  amiSectorSize, amiDeviceCharacteristics
};

/* ------------------------------------------------------------------ VFS methods */

/* The file is write protected: carry on read-only, as SQLite's Unix VFS does. */
static void make_read_only(int *pIsRw, int *pFlags){
  *pIsRw = 0;
  *pFlags = (*pFlags & ~(SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE)) | SQLITE_OPEN_READONLY;
}

static int amiOpen(sqlite3_vfs *pVfs, sqlite3_filename zName, sqlite3_file *pFile, int flags, int *pOutFlags){
  TR("open %s", zName ? zName : "(temp)");
  AmiFile *p = (AmiFile*)pFile;
  int isRw = (flags & SQLITE_OPEN_READWRITE) != 0;
  int isCreate = (flags & SQLITE_OPEN_CREATE) != 0;
  int isExcl = (flags & SQLITE_OPEN_EXCLUSIVE) != 0;
  char zTmp[MAXPATH];
  const char *zPath = zName;
  OsIdent *id = 0;
  Entry *e;
  sqlite3_mutex *g = table_mutex();
  int rc = SQLITE_OK, osrc;

  memset(p, 0, sizeof(*p));

  if( zName == 0 ){
    /* An anonymous temporary file: private, created now, removed when closed. */
    if( os_tempname(sizeof(zTmp), zTmp) ) return SQLITE_IOERR;
    zPath = zTmp;
    isRw = isCreate = 1;
    flags |= SQLITE_OPEN_DELETEONCLOSE;
  }else{
    if( os_ident_make(zPath, &id) ) return SQLITE_CANTOPEN;
  }

  /* The name to delete on close is made before the file exists, so running out of memory cannot leave
  ** a file behind that nothing will remove. */
  if( flags & SQLITE_OPEN_DELETEONCLOSE ){
    p->zDelete = sqlite3_mprintf("%s", zPath);
    if( !p->zDelete ){ if( id ) os_ident_free(id); return SQLITE_NOMEM; }
  }

  sqlite3_mutex_enter(g);
  e = id ? find_entry(id) : 0;
  if( e ){
    os_ident_free(id);
    if( isCreate && isExcl ){
      rc = SQLITE_CANTOPEN;                        /* it exists, and the caller wanted to create it */
    }else if( isRw && !e->rw ){
      /* Someone has it read-only and we need to write. The handle is replaced, so everyone else using
      ** it must be out: they hold e->io for each read and write. (Order: table mutex, then e->io;
      ** nothing takes them the other way round.) */
      sqlite3_int64 size = 0;
      sqlite3_mutex_enter(e->io);
      osrc = os_reopen_rw(e->f, &size);
      /* The file was unheld for a moment, so it may have changed. The size is taken as given only when
      ** the upgrade worked; otherwise (busy, write protected, or the hold lost) it is re-read before the
      ** next use, whatever the platform reports. */
      if( osrc == OS_OK ){ e->size = size; e->stale = 0; e->rw = 1; }   /* rw too: xSync reads it under io */
      else mark_stale(e);
      sqlite3_mutex_leave(e->io);
      if( osrc == OS_OK ){
        /* nothing more: the handle is exclusive now */
      }else if( osrc == OS_RDONLY && zName ){
        make_read_only(&isRw, &flags);       /* as it would have been had this been the first open */
      }else{
        rc = (osrc == OS_BUSY) ? SQLITE_BUSY : SQLITE_CANTOPEN;
      }
    }
  }else{
    OsFile *f = 0;
    sqlite3_int64 size = 0;
    osrc = os_open(zPath, isRw, isCreate, isExcl, &f, &size);
    if( osrc == OS_RDONLY && isRw && zName ){
      make_read_only(&isRw, &flags);
      osrc = os_open(zPath, 0, 0, 0, &f, &size);
    }
    if( osrc != OS_OK ){
      rc = (osrc == OS_BUSY) ? SQLITE_BUSY : SQLITE_CANTOPEN;
      if( id ) os_ident_free(id);
    }else{
      e = (Entry*)sqlite3_malloc(sizeof(Entry));
      if( !e ){
        os_close(f);
        if( id ) os_ident_free(id);
        rc = SQLITE_NOMEM;
      }else{
        memset(e, 0, sizeof(*e));                       /* sqlite3_malloc does not clear */
        e->io = sqlite3_mutex_alloc(SQLITE_MUTEX_FAST);   /* NULL, and harmless, if mutexes are off */
        e->id = id;
        e->f = f;
        e->size = size;
        e->refs = 0;
        e->rw = isRw;
        lm_db_init(&e->lm);
        e->next = gEntries;
        gEntries = e;
        gNumEntries++;
      }
    }
  }
  if( rc == SQLITE_OK && e ){
    e->refs++;
    p->e = e;
    lm_conn_init(&p->lc, &e->lm);
  }
  sqlite3_mutex_leave(g);
  if( rc != SQLITE_OK ){
    sqlite3_free(p->zDelete);
    p->zDelete = 0;
    return rc;
  }
  p->base.pMethods = &gIoMethods;
  if( pOutFlags ) *pOutFlags = flags;
  return SQLITE_OK;
}

static int amiDelete(sqlite3_vfs *pVfs, const char *zPath, int syncDir){
  TR("delete %s", zPath);
  OsIdent *id;
  int osrc, busy = 0;
  sqlite3_mutex *g = table_mutex();
  if( os_ident_make(zPath, &id) == OS_OK ){
    sqlite3_mutex_enter(g);
    busy = find_entry(id) != 0;          /* open in the library: AmigaDOS would refuse, so do we */
    sqlite3_mutex_leave(g);
    os_ident_free(id);
  }
  if( busy ) return SQLITE_IOERR_DELETE;
  osrc = os_delete(zPath);
  if( osrc == OS_NOENT ) return SQLITE_IOERR_DELETE_NOENT;
  if( osrc ) return SQLITE_IOERR_DELETE;
  /* Deleting the journal is what commits a transaction in DELETE mode; with synchronous=EXTRA SQLite
  ** asks for that to be durable too. */
  if( syncDir && os_sync_dir(zPath) ) return SQLITE_IOERR_DIR_FSYNC;
  return SQLITE_OK;
}

static int amiAccess(sqlite3_vfs *pVfs, const char *zPath, int flags, int *pResOut){
  TR("access %s %d", zPath, flags);
  OsIdent *id;
  int exists = 0, osrc;
  sqlite3_mutex *g = table_mutex();
  *pResOut = 0;
  if( os_ident_make(zPath, &id) == OS_OK ){
    TR("ident");
    sqlite3_mutex_enter(g);
    TR("entered");
    exists = find_entry(id) != 0;
    TR("found %d", exists);
    sqlite3_mutex_leave(g);
    os_ident_free(id);
    TR("freed");
  }
  if( !exists ){
    TR("exists?");
    osrc = os_exists(zPath, &exists);
    TR("exists=%d", exists);
    if( osrc ) return SQLITE_IOERR_ACCESS;
  }
  if( exists && flags == SQLITE_ACCESS_READWRITE ){
    int w = 1;
    if( os_writable(zPath, &w) ) w = 1;
    exists = w;
  }
  *pResOut = exists != 0;
  TR("access done");
  return SQLITE_OK;
}

static int amiFullPathname(sqlite3_vfs *pVfs, const char *zName, int nOut, char *zOut){
  TR("fullpath %s", zName);
  return os_fullpath(zName, nOut, zOut) ? SQLITE_CANTOPEN : SQLITE_OK;
}

static int amiRandomness(sqlite3_vfs *pVfs, int n, char *z){
  os_random(n, (unsigned char*)z);
  return n;
}

static int amiSleep(sqlite3_vfs *pVfs, int us){
  int ms = (us + 999) / 1000;
  os_sleep_ms(ms);
  return ms * 1000;
}

static int amiCurrentTimeInt64(sqlite3_vfs *pVfs, sqlite3_int64 *p){
  *p = os_time_ms();
  return SQLITE_OK;
}

static int amiCurrentTime(sqlite3_vfs *pVfs, double *p){
  sqlite3_int64 ms = os_time_ms();
  *p = (double)ms / 86400000.0;
  return SQLITE_OK;
}

static int amiGetLastError(sqlite3_vfs *pVfs, int n, char *z){ return 0; }

static sqlite3_vfs gVfs = {
  2,                       /* iVersion */
  sizeof(AmiFile),
  MAXPATH,
  0,                       /* pNext */
  "amiga",
  0,                       /* pAppData */
  amiOpen, amiDelete, amiAccess, amiFullPathname,
  0, 0, 0, 0,              /* dlopen, dlerror, dlsym, dlclose: no loadable extensions */
  amiRandomness, amiSleep, amiCurrentTime, amiGetLastError,
  amiCurrentTimeInt64
};

int amivfs_register(int makeDefault){
  return sqlite3_vfs_register(&gVfs, makeDefault);
}

void amivfs_set_reaper(void (*xReap)(void)){ gReap = xReap; }

void amivfs_close_all(void){
  sqlite3_mutex *g = table_mutex();
  sqlite3_mutex_enter(g);
  while( gEntries ){
    Entry *e = gEntries;
    gEntries = e->next;
    sqlite3_mutex_enter(e->io);       /* wait for any read or write in progress (order: table, then io) */
    os_close(e->f);
    e->f = 0;
    e->dead = 1;                      /* later I/O fails; a connection closed later just frees the entry */
    sqlite3_mutex_leave(e->io);
    if( e->id ){ os_ident_free(e->id); e->id = 0; }   /* the lock on the directory, too */
  }
  gNumEntries = 0;
  sqlite3_mutex_leave(g);
}

int amivfs_open_files(void){
  int n;
  sqlite3_mutex *g = table_mutex();
  sqlite3_mutex_enter(g);
  n = gNumEntries;
  sqlite3_mutex_leave(g);
  return n;
}
