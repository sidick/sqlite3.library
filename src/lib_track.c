/* Connections are recorded against the opener that made them, so that ones left open when it
** goes away (it exited without closing, or died) are closed and their locks released.
**
** A program's connections close through the ordinary path: sqlite3_close() rolls back an open
** transaction and releases every lock, which is what an untidy exit has to end up with. */
#include "amilib.h"

struct Tracked {
  Tracked *next;
  sqlite3 *db;
};

#ifndef __mc68000__
/* Host build, for the ABI test: no opener, nothing tracked. (Weak: the tracking test supplies one.) */
__attribute__((weak)) OpenerState *amilib_state(void *base){ (void)base; return 0; }
#endif

/* One mutex for every opener's list: they are short and touched only at open and close. */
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
  m = listMutex();
  sqlite3_mutex_enter(m);
  t->next = st->dbs;
  st->dbs = t;
  sqlite3_mutex_leave(m);
}

static void untrack(OpenerState *st, sqlite3 *db)
{
  Tracked **pp, *t = 0;
  sqlite3_mutex *m = listMutex();
  sqlite3_mutex_enter(m);
  for(pp=&st->dbs; *pp; pp=&(*pp)->next){
    if( (*pp)->db==db ){ t = *pp; *pp = t->next; break; }
  }
  sqlite3_mutex_leave(m);
  sqlite3_free(t);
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

static int afterClose(void *base, int rc, sqlite3 *db)
{
  OpenerState *st = amilib_state(base);
  if( rc==SQLITE_OK && st ) untrack(st, db);
  return rc;
}
int amilib_close(void *base, sqlite3 *db){ return afterClose(base, sqlite3_close(db), db); }
int amilib_close_v2(void *base, sqlite3 *db){ return afterClose(base, sqlite3_close_v2(db), db); }

/* Called with no library locks held. Statements the client left unfinalized are finalized first,
** so the connection really closes (close_v2 would leave it a zombie, still holding its locks).
** Blob handles and backups cannot be enumerated; one left open keeps the connection a zombie. */
void amilib_reap(OpenerState *st)
{
  sqlite3_mutex *m = listMutex();
  for(;;){
    Tracked *t;
    sqlite3_stmt *s;
    sqlite3_mutex_enter(m);
    t = st->dbs;
    if( t ) st->dbs = t->next;
    sqlite3_mutex_leave(m);
    if( !t ) break;
    while( (s = sqlite3_next_stmt(t->db, 0))!=0 ) sqlite3_finalize(s);
    sqlite3_close_v2(t->db);
    sqlite3_free(t);
  }
}
