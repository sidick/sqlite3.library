/* Connections are recorded against the opener that made them, so that ones left open when it
** goes away are dealt with and their locks released.
**
** An opener that calls CloseLibrary with connections still open is alive, its code loaded: they close
** through the ordinary path, sqlite3_close() rolling back an open transaction. One found dead by the
** reaper (lib_main.c) is different: closing calls into the client (destructors, a virtual table's
** xDisconnect), whose code has been unloaded. Its connections are abandoned instead (abandon()). */
#include "amilib.h"
#include "amivfs.h"

struct Tracked {
  Tracked *next;
  sqlite3 *db;
  OpenerState *owner;
};

#ifndef __mc68000__
/* Host build, for the ABI test: no opener, nothing tracked. (Weak: the tracking test supplies one.) */
__attribute__((weak)) OpenerState *amilib_state(void *base){ (void)base; return 0; }
#endif

/* Every opener's connections are in one list, each with its owner: a connection can be closed
** through a different opener's base than the one that opened it (a handle passed between a
** program's tasks), and the list is short, touched only at open and close. */
static Tracked *gList;

static sqlite3_mutex *listMutex(void)
{
  return sqlite3_mutex_alloc(SQLITE_MUTEX_STATIC_APP1);
}

static void track(OpenerState *st, sqlite3 *db)
{
  Tracked *t = (Tracked*)sqlite3_malloc(sizeof(*t));
  sqlite3_mutex *m;
  if( !t ) return;              /* untracked: it just will not be closed for the client */
  t->db = db;
  t->owner = st;
  m = listMutex();
  sqlite3_mutex_enter(m);
  t->next = gList;
  gList = t;
  sqlite3_mutex_leave(m);
}

/* Takes the entry out of the list and returns it (0 if the connection is not tracked). */
static Tracked *untrack(sqlite3 *db)
{
  Tracked **pp, *t = 0;
  sqlite3_mutex *m = listMutex();
  sqlite3_mutex_enter(m);
  for(pp=&gList; *pp; pp=&(*pp)->next){
    if( (*pp)->db==db ){ t = *pp; *pp = t->next; break; }
  }
  sqlite3_mutex_leave(m);
  return t;
}

static int afterOpen(void *base, int rc, sqlite3 **ppDb)
{
  OpenerState *st = amilib_state(base);
  /* A failed open may still hand back a connection that needs closing. */
  if( st && ppDb && *ppDb ) track(st, *ppDb);
  return rc;
}

int amilib_open(void *base, const char *z, sqlite3 **pp){ return afterOpen(base, sqlite3_open(z, pp), pp); }
int amilib_open16(void *base, const void *z, sqlite3 **pp){ return afterOpen(base, sqlite3_open16(z, pp), pp); }
int amilib_open_v2(void *base, const char *z, sqlite3 **pp, int flags, const char *zVfs)
{
  return afterOpen(base, sqlite3_open_v2(z, pp, flags, zVfs), pp);
}

/* The entry is taken out before the close, not after: once the connection is freed its address can
** be handed to another open, and an entry left behind would then be taken for the new one. If the
** close refuses (busy: statements still open), it goes back. close_v2 with statements open returns
** OK and leaves a zombie that frees itself when the last is finalized; that one is not tracked
** any more, so a client that dies in that state leaves the zombie's locks (docs/locking.md). */
static int closeTracked(sqlite3 *db, int (*xClose)(sqlite3 *))
{
  Tracked *t = untrack(db);
  int rc = xClose(db);
  if( t ){
    if( rc==SQLITE_OK ){
      sqlite3_free(t);
    }else{
      sqlite3_mutex *m = listMutex();
      sqlite3_mutex_enter(m);
      t->next = gList;
      gList = t;
      sqlite3_mutex_leave(m);
    }
  }
  return rc;
}
int amilib_close(void *base, sqlite3 *db){ (void)base; return closeTracked(db, sqlite3_close); }
int amilib_close_v2(void *base, sqlite3 *db){ (void)base; return closeTracked(db, sqlite3_close_v2); }

/* The connection's hooks are cleared before anything that could call them: a rollback calls the rollback
** hook, and a close announces itself to a trace callback. */
static void clearHooks(sqlite3 *db)
{
  sqlite3_trace_v2(db, 0, 0, 0);
  sqlite3_rollback_hook(db, 0, 0);
  sqlite3_commit_hook(db, 0, 0);
  sqlite3_update_hook(db, 0, 0);
  sqlite3_progress_handler(db, 0, 0, 0);
  sqlite3_busy_handler(db, 0, 0);
  sqlite3_set_authorizer(db, 0, 0);
  sqlite3_collation_needed(db, 0, 0);
}

/* Databases whose dead writer left a journal on disk, waiting to be rolled back (amilib_recover). */
typedef struct Recover { struct Recover *next; char *path, *journal; int tries; } Recover;
static Recover *gRecover;

static void queueRecover(sqlite3_filename path)
{
  Recover *r = (Recover *)sqlite3_malloc(sizeof(*r));
  sqlite3_mutex *m = listMutex();
  const char *z;
  if( !r ) return;                                  /* then the next opener recovers it */
  r->path = sqlite3_mprintf("%s", path);
  z = sqlite3_filename_journal(path);               /* the name SQLite gave it */
  r->journal = z ? sqlite3_mprintf("%s", z) : sqlite3_mprintf("%s-journal", path);
  if( !r->path || !r->journal ){ sqlite3_free(r->path); sqlite3_free(r->journal); sqlite3_free(r); return; }
  r->tries = 0;
  sqlite3_mutex_enter(m);
  r->next = gRecover;
  gRecover = r;
  sqlite3_mutex_leave(m);
}

/* A dead client's connection. Nothing it registered is called: it is never closed, and its statements are
** never finalized. Its database and journal files are released underneath SQLite (amivfs_abandon), which
** drops its locks; the clean pages in its cache are freed, the rest of it stays allocated until the library
** is expunged. A write it left open is not rolled back by it: the journal stays on disk, and the database is
** queued for amilib_recover.
**
** What the journal pointer shows, for each database with a write open:
**   none open      no page has been changed yet, or journal_mode=OFF. Nothing can be undone; under OFF
**                  the file is left as SQLite leaves it after a crash.
**   one of ours    a journal on disk: recovered from it.
**   another kind   a journal in memory (journal_mode=MEMORY, or a memdb database). Nothing on disk to roll
**                  back from, and pages may already be in the file, so the connection is rolled back in
**                  memory, which can call client code (docs/locking.md). */
static void abandon(sqlite3 *db)
{
  int i, inMemory = 0;
  const char *z;
  clearHooks(db);
  for(i=0; (z = sqlite3_db_name(db, i))!=0; i++){
    sqlite3_file *j = 0;
    sqlite3_filename path = sqlite3_db_filename(db, z);
    if( !path || !path[0] || sqlite3_txn_state(db, z)!=SQLITE_TXN_WRITE ) continue;
    sqlite3_file_control(db, z, SQLITE_FCNTL_JOURNAL_POINTER, &j);
    if( !j || !j->pMethods ) continue;
    if( amivfs_owns(j) ) queueRecover(path);
    else inMemory = 1;
  }
  if( inMemory ) sqlite3_exec(db, "ROLLBACK", 0, 0, 0);
  sqlite3_db_release_memory(db);                    /* clean pages only: no I/O, no callbacks */
  for(i=0; (z = sqlite3_db_name(db, i))!=0; i++){
    sqlite3_file *f = 0, *j = 0;
    sqlite3_file_control(db, z, SQLITE_FCNTL_FILE_POINTER, &f);
    sqlite3_file_control(db, z, SQLITE_FCNTL_JOURNAL_POINTER, &j);
    amivfs_abandon(j);
    amivfs_abandon(f);
  }
}

/* True if a dead writer's database is waiting to be recovered: the caller need not switch stacks if not. */
int amilib_recover_pending(void)
{
  sqlite3_mutex *m = listMutex();
  int yes;
  sqlite3_mutex_enter(m);
  yes = gRecover!=0;
  sqlite3_mutex_leave(m);
  return yes;
}

/* Is the file there? A journal that is not has been rolled back by someone else; a database that is not has
** been deleted. Both are ours (abandon() checked), and ours is the only VFS, the default. */
static int fileExists(const char *name)
{
  sqlite3_vfs *vfs = sqlite3_vfs_find(0);
  int res = 1;                                      /* unsure: try */
  if( !vfs || vfs->xAccess(vfs, name, SQLITE_ACCESS_EXISTS, &res)!=SQLITE_OK ) res = 1;
  return res;
}

/* Roll back what dead writers left, by opening each database with a connection of the library's own: SQLite
** finds the journal hot and rolls it back, as after a crash. No other connection can be reading it at the
** time (a journal is only made hot under an exclusive lock, which the dead writer held until abandoned), but
** another can have found the same journal first: once it is gone, the entry is dropped.
**
** An attempt that fails for a reason that may pass (busy, out of memory, an I/O error, or a file that cannot
** be opened: on AmigaDOS, a disk taken out of its drive) leaves the entry queued for the next call, which
** is at a later OpenLibrary (lib_main.c), for RECOVER_TRIES attempts in all. After that the next program
** that opens the database for writing recovers it, as SQLite always does. Called with no library locks
** held, after every dead opener found in the pass has been abandoned. */
#define RECOVER_TRIES 20
void amilib_recover(void)
{
  sqlite3_mutex *m = listMutex();
  Recover *todo, *again = 0, **tail = &again, *r;
  sqlite3_mutex_enter(m);
  todo = gRecover;
  gRecover = 0;
  sqlite3_mutex_leave(m);
  while( (r = todo)!=0 ){
    int rc = SQLITE_OK;
    todo = r->next;
    if( fileExists(r->journal) && fileExists(r->path) ){
      sqlite3 *db = 0;
      rc = sqlite3_open_v2(r->path, &db, SQLITE_OPEN_READWRITE, 0);
      if( rc==SQLITE_OK ) rc = sqlite3_exec(db, "SELECT count(*) FROM sqlite_schema", 0, 0, 0);
      sqlite3_close(db);
    }
    if( rc!=SQLITE_OK && ++r->tries<RECOVER_TRIES ){
      switch( rc & 0xff ){
        case SQLITE_BUSY: case SQLITE_LOCKED: case SQLITE_NOMEM: case SQLITE_IOERR: case SQLITE_CANTOPEN:
          *tail = r; tail = &r->next; r->next = 0;    /* put back after the loop: not seen again this call */
          continue;
      }
    }
    sqlite3_free(r->path);
    sqlite3_free(r->journal);
    sqlite3_free(r);
  }
  if( again ){
    sqlite3_mutex_enter(m);
    *tail = gRecover;
    gRecover = again;
    sqlite3_mutex_leave(m);
  }
}

/* Called with no library locks held. For a live opener, statements the client left unfinalized are
** finalized first, so the connection really closes (close_v2 would leave it a zombie, still holding its
** locks); blob handles and backups cannot be enumerated, and one left open keeps the connection a zombie.
** A dead opener's are abandoned (abandon()); call amilib_recover afterwards. */
void amilib_reap(OpenerState *st, int dead)
{
  sqlite3_mutex *m = listMutex();
  for(;;){
    Tracked **pp, *t = 0;
    sqlite3_stmt *s;
    sqlite3_mutex_enter(m);
    for(pp=&gList; *pp; pp=&(*pp)->next){
      if( (*pp)->owner==st ){ t = *pp; *pp = t->next; break; }
    }
    sqlite3_mutex_leave(m);
    if( !t ) break;
    if( dead ){
      abandon(t->db);
    }else{
      clearHooks(t->db);
      while( (s = sqlite3_next_stmt(t->db, 0))!=0 ) sqlite3_finalize(s);
      sqlite3_close_v2(t->db);
    }
    sqlite3_free(t);
  }
}

/* True if the opener still has connections (for the tests, and the reaper's bookkeeping). */
int amilib_tracked(OpenerState *st)
{
  Tracked *t;
  int n = 0;
  sqlite3_mutex *m = listMutex();
  sqlite3_mutex_enter(m);
  for(t=gList; t; t=t->next) if( t->owner==st ) n++;
  sqlite3_mutex_leave(m);
  return n;
}
