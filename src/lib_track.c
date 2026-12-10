/* Connections are recorded against the opener that made them, so that ones left open when it
** goes away are closed (on CloseLibrary; a client that dies without it is found by the reaper, lib_main.c) and their locks released.
**
** A program's connections close through the ordinary path: sqlite3_close() rolls back an open
** transaction and releases every lock, which is what an untidy exit has to end up with. */
#include "amilib.h"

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

/* Called with no library locks held. Statements the client left unfinalized are finalized first,
** so the connection really closes (close_v2 would leave it a zombie, still holding its locks).
** Blob handles and backups cannot be enumerated; one left open keeps the connection a zombie.
**
** The connection's hooks are cleared first: closing rolls back an open transaction (the rollback hook)
** and announces itself (a trace callback), and the client is either gone, its code unloaded, or in the
** middle of exiting, its files closed. Destructors cannot be cleared this way (functions' xDestroy,
** bound values', virtual tables'): SQLite calls them as it closes (docs/locking.md). */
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

void amilib_reap(OpenerState *st)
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
    clearHooks(t->db);
    while( (s = sqlite3_next_stmt(t->db, 0))!=0 ) sqlite3_finalize(s);
    sqlite3_close_v2(t->db);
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
