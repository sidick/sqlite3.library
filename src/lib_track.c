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

/* A dead client's connection. Nothing it registered is called: it is never closed, and its statements are
** never finalized. Its database and journal files are released underneath SQLite (amivfs_abandon), which
** drops its locks; the connection's memory stays allocated until the library is expunged. A write it left
** open is not rolled back by it: the journal stays on disk, and a fresh connection of the library's own
** opens each such database at once, so SQLite rolls it back there as after a crash.
**
** A journal kept in memory (journal_mode=MEMORY, or OFF) leaves nothing on disk to roll back from, and
** pages may already have been written to the file. Such a connection is rolled back in memory first,
** which calls client code only if one of its virtual tables took part in the write (docs/locking.md). */
/* Is this database's journal kept in memory, or not kept (journal_mode MEMORY or OFF)? */
static int journalInMemory(sqlite3 *db, const char *schema)
{
  sqlite3_stmt *st = 0;
  char *sql = sqlite3_mprintf("PRAGMA \"%w\".journal_mode", schema);
  int yes = 0;
  if( sql && sqlite3_prepare_v2(db, sql, -1, &st, 0)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW ){
    const char *m = (const char *)sqlite3_column_text(st, 0);
    yes = m && (!sqlite3_stricmp(m, "memory") || !sqlite3_stricmp(m, "off"));
  }
  sqlite3_finalize(st);
  sqlite3_free(sql);
  return yes;
}

static void abandon(sqlite3 *db)
{
  char *recover[8];
  int i, n = 0, inMemory = 0;
  const char *z;
  clearHooks(db);
  for(i=0; (z = sqlite3_db_name(db, i))!=0; i++){
    sqlite3_file *f = 0, *j = 0;
    const char *path = sqlite3_db_filename(db, z);
    if( !path || !path[0] || sqlite3_txn_state(db, z)!=SQLITE_TXN_WRITE ) continue;
    sqlite3_file_control(db, z, SQLITE_FCNTL_FILE_POINTER, &f);
    sqlite3_file_control(db, z, SQLITE_FCNTL_JOURNAL_POINTER, &j);
    if( journalInMemory(db, z) ) inMemory = 1;
    /* a journal is opened at the first page changed: if none is, nothing has been written */
    else if( f && j && j->pMethods && j->pMethods==f->pMethods && n<(int)(sizeof(recover)/sizeof(recover[0])) ){
      recover[n++] = sqlite3_mprintf("%s", path);   /* beyond 8, the next opener recovers it */
    }
  }
  if( inMemory ){
    sqlite3_exec(db, "ROLLBACK", 0, 0, 0);
    while( n>0 ) sqlite3_free(recover[--n]);    /* nothing left to recover */
  }
  for(i=0; (z = sqlite3_db_name(db, i))!=0; i++){
    sqlite3_file *f = 0, *j = 0;
    sqlite3_file_control(db, z, SQLITE_FCNTL_FILE_POINTER, &f);
    sqlite3_file_control(db, z, SQLITE_FCNTL_JOURNAL_POINTER, &j);
    amivfs_abandon(j);
    amivfs_abandon(f);
  }
  while( n>0 ){
    sqlite3 *r = 0;
    char *path = recover[--n];
    if( path && sqlite3_open_v2(path, &r, SQLITE_OPEN_READWRITE, 0)==SQLITE_OK ){
      sqlite3_exec(r, "SELECT count(*) FROM sqlite_schema", 0, 0, 0);   /* reading finds the journal hot */
    }
    sqlite3_close(r);
    sqlite3_free(path);
  }
}

/* Called with no library locks held. For a live opener, statements the client left unfinalized are
** finalized first, so the connection really closes (close_v2 would leave it a zombie, still holding its
** locks); blob handles and backups cannot be enumerated, and one left open keeps the connection a zombie.
** A dead opener's are abandoned. */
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
