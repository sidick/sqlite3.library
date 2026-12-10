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
  int busy;                /* a task is opening, upgrading or closing the file outside the table mutex;
                           ** an open of the same name waits for it (wait_for) */
  int waiting;             /* tasks in wait_for: they hold a pointer to the entry */
  int gone;                /* out of the table (closed, failed to open, or taken out by amivfs_close_all());
                           ** the last connection or waiter out frees it */
  int dead;                /* the handle has been released: I/O on it fails. Set under io while connections
                           ** may be using it (release_entry) */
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

static void free_entry(Entry *e){
  if( e->id ) os_ident_free(e->id);                /* a released entry already gave this up */
  sqlite3_mutex_free(e->io);
  sqlite3_free(e);
}

/* Nothing refers to it any more. Called under the table mutex. */
static int unused(const Entry *e){ return e->gone && e->refs == 0 && e->waiting == 0 && !e->busy; }

/* Release the handle: later I/O on the entry fails. Waits for a read or write in progress. */
static void release_entry(Entry *e){
  sqlite3_mutex_enter(e->io);
  if( e->f ) os_close(e->f);
  e->f = 0;
  e->dead = 1;
  sqlite3_mutex_leave(e->io);
}

/*
** Opening a file, upgrading it to read-write and closing it are DOS calls that can take a long time (a floppy
** spinning up, a network handler), so they are made outside the table mutex: lock calls and opens of other
** files carry on meanwhile. The entry is marked busy for the duration (begin_work, end_work). A task that
** finds it busy keeps hold of it and sleeps a tick at a time until it is not, then looks the name up again.
** (Not by blocking on a mutex the worker holds: exec hands a released semaphore to the next waiter whether it
** runs or not, so a worker that took it back under the table mutex could stall everyone behind that waiter. An
** upgrade does hold e->io, but only connections' I/O waits for that, never with the table mutex held.)
** Called with the table mutex held while e is busy; returns with it released. A worker that never finishes (its
** task killed inside the call) leaves the name waited on for good, and after an upgrade the file's I/O as well,
** as it would have left the whole table when the work was done under the table mutex.
**
** Order: the table mutex, then an entry's io. Nothing waits for the table mutex while holding an io.
*/
static void begin_work(Entry *e){ e->busy = 1; }

/* Called under the table mutex. amivfs_close_all() leaves a busy entry to the task working on it: if it took e
** out of the table meanwhile, the handle is released here (with the table mutex let go and taken again), and
** the result is 1. e stays busy until then, so no waiter frees it. */
static int end_work(Entry *e){
  sqlite3_mutex *g = table_mutex();
  int gone = e->gone;
  if( gone && !e->dead ){             /* dead: put_entry, closing it, has released it already */
    sqlite3_mutex_leave(g);
    release_entry(e);
    sqlite3_mutex_enter(g);
  }
  e->busy = 0;
  return gone;
}

static void wait_for(Entry *e){
  sqlite3_mutex *g = table_mutex();
  int gone;
  e->waiting++;
  do{
    sqlite3_mutex_leave(g);
    os_sleep_ms(20);
    sqlite3_mutex_enter(g);
  }while( e->busy );
  e->waiting--;
  gone = unused(e);
  sqlite3_mutex_leave(g);
  if( gone ) free_entry(e);
}

/* Look a name up, waiting out any open, upgrade or close of it in progress. Returns with the table mutex
** held, and the entry (not busy) or NULL. */
static Entry *find_settled(const OsIdent *id){
  sqlite3_mutex *g = table_mutex();
  Entry *e;
  for(;;){
    sqlite3_mutex_enter(g);
    e = find_entry(id);
    if( !e || !e->busy ) return e;
    wait_for(e);
  }
}

/* Drop one use of e. Called with the table mutex held; returns with it released. The last one out closes the
** file, outside the table mutex but with the entry still in the table and busy, so an open of the same name
** waits for the close rather than finding the file still held by us and reporting it busy. */
static void put_entry(Entry *e){
  sqlite3_mutex *g = table_mutex();
  int gone;
  if( --e->refs == 0 && !e->gone ){
    begin_work(e);
    sqlite3_mutex_leave(g);
    release_entry(e);                   /* no connections, and amivfs_close_all() leaves it to us */
    sqlite3_mutex_enter(g);
    if( !end_work(e) ){                 /* amivfs_close_all() may have taken it out meanwhile */
      Entry **pp = &gEntries;
      while( *pp != e ) pp = &(*pp)->next;
      *pp = e->next;
      gNumEntries--;
      e->gone = 1;
    }
  }
  gone = unused(e);
  sqlite3_mutex_leave(g);
  if( gone ) free_entry(e);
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
  put_entry(e);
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

/* A file not in the table: put it in, busy, and open it with the table mutex released (see begin_work). Called
** with the table mutex held; returns with it released, and on success with e holding the caller's use. Takes
** over *pId. */
static int open_entry(const char *zPath, int named, OsIdent **pId, int *pIsRw, int isCreate, int *pFlags,
                      Entry **pp){
  sqlite3_mutex *g = table_mutex();
  int isExcl = (*pFlags & SQLITE_OPEN_EXCLUSIVE) != 0;
  Entry *e = (Entry*)sqlite3_malloc(sizeof(Entry));
  OsFile *f = 0;
  sqlite3_int64 size = 0;
  int osrc;
  if( !e ){ sqlite3_mutex_leave(g); return SQLITE_NOMEM; }
  memset(e, 0, sizeof(*e));                       /* sqlite3_malloc does not clear */
  e->io = sqlite3_mutex_alloc(SQLITE_MUTEX_FAST);   /* NULL, and harmless, if mutexes are off */
  e->id = *pId;
  *pId = 0;
  e->refs = 1;
  lm_db_init(&e->lm);
  begin_work(e);
  e->next = gEntries;
  gEntries = e;
  gNumEntries++;
  sqlite3_mutex_leave(g);

  osrc = os_open(zPath, *pIsRw, isCreate, isExcl, &f, &size);
  if( osrc == OS_RDONLY && *pIsRw && named ){
    make_read_only(pIsRw, pFlags);
    osrc = os_open(zPath, 0, 0, 0, &f, &size);
  }
  if( osrc == OS_OK ){ e->f = f; e->size = size; e->rw = *pIsRw; }   /* no connections yet: no I/O */

  sqlite3_mutex_enter(g);
  if( end_work(e) ) osrc = OS_IO;     /* amivfs_close_all() meanwhile */
  if( osrc == OS_OK ){
    sqlite3_mutex_leave(g);
    *pp = e;
    return SQLITE_OK;
  }
  put_entry(e);                       /* out of the table again */
  return osrc == OS_BUSY ? SQLITE_BUSY : SQLITE_CANTOPEN;
}

/* Someone has the file read-only and we need to write. The handle is replaced, so everyone else using it must
** be out: they hold e->io for each read and write. Done outside the table mutex, the entry busy meanwhile.
** Called with the table mutex held; returns with it released, and on success with e holding the caller's use. */
static int upgrade_entry(Entry *e, int *pIsRw, int *pFlags){
  sqlite3_mutex *g = table_mutex();
  sqlite3_int64 size = 0;
  int osrc;
  begin_work(e);
  e->refs++;                          /* ours: the others closing meanwhile do not close the file */
  sqlite3_mutex_leave(g);
  sqlite3_mutex_enter(e->io);         /* waits for the others' reads */
  osrc = os_reopen_rw(e->f, &size);
  /* The file was unheld for a moment, so it may have changed. The size is taken as given only when the
  ** upgrade worked; otherwise (busy, write protected, or the hold lost) it is re-read before the next use,
  ** whatever the platform reports. */
  if( osrc == OS_OK ){ e->size = size; e->stale = 0; e->rw = 1; }   /* rw too: xSync reads it under io */
  else mark_stale(e);
  sqlite3_mutex_leave(e->io);
  sqlite3_mutex_enter(g);
  if( end_work(e) ) osrc = OS_IO;     /* amivfs_close_all() meanwhile */
  if( osrc == OS_OK || osrc == OS_RDONLY ){
    if( osrc == OS_RDONLY ) make_read_only(pIsRw, pFlags);   /* as it would have been had this been the first open */
    sqlite3_mutex_leave(g);
    return SQLITE_OK;
  }
  put_entry(e);
  return osrc == OS_BUSY ? SQLITE_BUSY : SQLITE_CANTOPEN;
}

static int amiOpen(sqlite3_vfs *pVfs, sqlite3_filename zName, sqlite3_file *pFile, int flags, int *pOutFlags){
  TR("open %s", zName ? zName : "(temp)");
  AmiFile *p = (AmiFile*)pFile;
  int isRw = (flags & SQLITE_OPEN_READWRITE) != 0;
  int isCreate = (flags & SQLITE_OPEN_CREATE) != 0;
  char zTmp[MAXPATH];
  const char *zPath = zName;
  OsIdent *id = 0;
  Entry *e;
  int rc;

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

  /* Each of these returns with the table mutex released. */
  if( id ) e = find_settled(id);
  else{ sqlite3_mutex_enter(table_mutex()); e = 0; }
  if( !e ){
    rc = open_entry(zPath, zName != 0, &id, &isRw, isCreate, &flags, &e);
  }else if( isCreate && (flags & SQLITE_OPEN_EXCLUSIVE) ){
    sqlite3_mutex_leave(table_mutex());
    rc = SQLITE_CANTOPEN;                          /* it exists, and the caller wanted to create it */
  }else if( isRw && !e->rw ){
    rc = upgrade_entry(e, &isRw, &flags);
  }else{
    e->refs++;
    sqlite3_mutex_leave(table_mutex());
    rc = SQLITE_OK;
  }
  if( id ) os_ident_free(id);                      /* not taken over by a new entry */
  if( rc != SQLITE_OK ){
    sqlite3_free(p->zDelete);
    p->zDelete = 0;
    return rc;
  }
  p->e = e;
  lm_conn_init(&p->lc, &e->lm);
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
    busy = find_settled(id) != 0;        /* open in the library: AmigaDOS would refuse, so do we */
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
    exists = find_settled(id) != 0;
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

void amivfs_abandon(sqlite3_file *f){
  if( amivfs_owns(f) ) amiClose(f);                    /* closing twice is harmless: amiClose clears p->e */
}

int amivfs_owns(sqlite3_file *f){ return f && f->pMethods == &gIoMethods; }

void amivfs_close_all(void){
  sqlite3_mutex *g = table_mutex();
  sqlite3_mutex_enter(g);
  while( gEntries ){
    Entry *e = gEntries;
    gEntries = e->next;
    e->gone = 1;                      /* a connection closed later just frees the entry */
    /* Waits for a read or write in progress. A file being opened, upgraded or closed is left to the task doing
    ** that, which releases it when done (end_work): waiting for it here would stall everyone, and at expunge
    ** no live client is inside a call, so such a task is a dead one, which would never finish. Its file and
    ** entry are then never released: it may be inside the DOS call on that very handle. */
    if( !e->busy ) release_entry(e);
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
