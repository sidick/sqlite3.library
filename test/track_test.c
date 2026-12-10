/* An opener that leaves connections open. One that is alive (it called CloseLibrary) has them closed:
** what was in flight is rolled back, and its destructors run, its code being loaded. One that is dead
** has them abandoned: none of its code is called, its files are released, and a write in flight is
** rolled back from the journal on disk (or in memory, for a memory journal). Host build, over the real
** VFS. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "amilib.h"

static OpenerState gState;
OpenerState *amilib_state(void *base){ return base ? &gState : 0; }

static int fails;
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } }while(0)

static int gDestroyed;                     /* client code run at close: destructors */
static void destroy(void *p){ (void)p; gDestroyed++; }
static void fn(sqlite3_context *c, int n, sqlite3_value **v){ (void)n; (void)v; sqlite3_result_int(c, 1); }
static int coll(void *p, int a, const void *x, int b, const void *y){ (void)p; return a!=b ? a-b : memcmp(x, y, a); }
static sqlite3_module gModule;             /* never used, only registered: its xDestroy is the point */

static long scalar(sqlite3 *db, const char *sql)
{
  sqlite3_stmt *st; long v = -1;
  if( sqlite3_prepare_v2(db, sql, -1, &st, 0)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW ) v = sqlite3_column_int(st, 0);
  sqlite3_finalize(st);
  return v;
}

/* Open a connection for the opener, give it everything a client can leave a destructor in, and leave it
** in the middle of a write large enough that pages have reached the file. */
static sqlite3 *leaveWriting(void *base, const char *path, const char *journalMode)
{
  static char blob[100];
  sqlite3 *a; sqlite3_stmt *st; char sql[200]; struct stat before, after;
  stat(path, &before);
  CHECK(amilib_open(base, path, &a)==SQLITE_OK);
  snprintf(sql, sizeof(sql), "PRAGMA journal_mode=%s; PRAGMA cache_size=2", journalMode);
  CHECK(sqlite3_exec(a, sql, 0, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_create_function_v2(a, "f", 0, SQLITE_UTF8, 0, fn, 0, 0, destroy)==SQLITE_OK);
  CHECK(sqlite3_create_collation_v2(a, "c", SQLITE_UTF8, 0, coll, destroy)==SQLITE_OK);
  CHECK(sqlite3_create_module_v2(a, "m", &gModule, 0, destroy)==SQLITE_OK);
  CHECK(sqlite3_exec(a, "BEGIN; INSERT INTO t SELECT randomblob(500) FROM t, t, t", 0, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(a, "SELECT ?", -1, &st, 0)==SQLITE_OK);        /* left unfinalized */
  CHECK(sqlite3_bind_blob(st, 1, blob, sizeof(blob), destroy)==SQLITE_OK);
  stat(path, &after);
  CHECK(after.st_size > before.st_size);                 /* pages reached the file: undoing them is needed */
  return a;
}

/* What a dead opener leaves must not hold anyone up, and its write must be gone. */
static void checkRecovered(const char *path, const char *what)
{
  char journal[80]; sqlite3 *o; int f0 = fails;
  snprintf(journal, sizeof(journal), "%s-journal", path);
  CHECK(access(journal, 0)!=0);                          /* rolled back at once, by the reaper */
  CHECK(sqlite3_open(path, &o)==SQLITE_OK);
  sqlite3_busy_timeout(o, 0);
  CHECK(scalar(o, "SELECT count(*) FROM t")==10);
  CHECK(scalar(o, "PRAGMA integrity_check")==0);        /* "ok" reads as 0 */
  CHECK(sqlite3_exec(o, "INSERT INTO t VALUES(1)", 0, 0, 0)==SQLITE_OK);
  sqlite3_close(o);
  if( fails>f0 ) printf("  (after %s)\n", what);
}

static void fresh(const char *path)
{
  sqlite3 *s;
  unlink(path);
  sqlite3_open(path, &s);
  sqlite3_exec(s, "CREATE TABLE t(x); WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<10)"
                  " INSERT INTO t SELECT randomblob(500) FROM n", 0, 0, 0);
  sqlite3_close(s);
}

int main(void)
{
  char path[64]; sqlite3 *a, *b, *other; sqlite3_stmt *st; int n = 0;
  extern int os_config(void);
  void *base = &gState;
  if( os_config()!=SQLITE_OK ) return 2;
  sprintf(path, "/tmp/track_%d.db", (int)getpid());
  unlink(path);

  /* alive: closed, rolled back */
  CHECK(amilib_open(base, path, &a)==SQLITE_OK);
  CHECK(sqlite3_exec(a, "CREATE TABLE t(x); INSERT INTO t VALUES(1)", 0, 0, 0)==SQLITE_OK);
  /* a second database, closed properly: it must not be reaped twice */
  CHECK(amilib_open(base, ":memory:", &b)==SQLITE_OK);
  CHECK(amilib_close(base, b)==SQLITE_OK);
  /* the first is left in the middle of a write, with a statement unfinalized */
  CHECK(sqlite3_create_function_v2(a, "f", 0, SQLITE_UTF8, 0, fn, 0, 0, destroy)==SQLITE_OK);
  CHECK(sqlite3_exec(a, "BEGIN; INSERT INTO t VALUES(2)", 0, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(a, "SELECT x FROM t", -1, &st, 0)==SQLITE_OK);
  CHECK(sqlite3_step(st)==SQLITE_ROW);

  /* another connection in the same library is held out */
  CHECK(sqlite3_open(path, &other)==SQLITE_OK);
  sqlite3_busy_timeout(other, 0);
  CHECK(sqlite3_exec(other, "INSERT INTO t VALUES(3)", 0, 0, 0)==SQLITE_BUSY);

  gDestroyed = 0;
  amilib_reap(&gState, 0);
  CHECK(amilib_tracked(&gState)==0);
  CHECK(gDestroyed==1);                                   /* alive: its destructor runs as it closes */

  CHECK(sqlite3_exec(other, "INSERT INTO t VALUES(3)", 0, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(other, "SELECT count(*), max(x) FROM t", -1, &st, 0)==SQLITE_OK);
  CHECK(sqlite3_step(st)==SQLITE_ROW);
  n = sqlite3_column_int(st, 0);
  CHECK(n==2 && sqlite3_column_int(st, 1)==3);   /* 1 and 3: the uncommitted 2 was rolled back */
  sqlite3_finalize(st);
  sqlite3_close(other);

  /* dead, a journal on disk: abandoned, no client code, rolled back from the journal */
  fresh(path);
  leaveWriting(base, path, "delete");
  gDestroyed = 0;
  amilib_reap(&gState, 1);
  amilib_recover();
  CHECK(!amilib_recover_pending());
  CHECK(amilib_tracked(&gState)==0);
  CHECK(gDestroyed==0);
  checkRecovered(path, "a journal on disk");

  /* dead, and a live program opens the database first: it rolls the journal back itself, and the queued
  ** recovery is dropped without opening the database */
  fresh(path);
  leaveWriting(base, path, "delete");
  amilib_reap(&gState, 1);
  CHECK(amilib_recover_pending());
  { sqlite3 *o;
    CHECK(sqlite3_open(path, &o)==SQLITE_OK);
    CHECK(scalar(o, "SELECT count(*) FROM t")==10);       /* this read rolls the journal back */
    sqlite3_close(o); }
  checkRecovered(path, "a live program recovered first");
  chmod(path, 0);                                         /* opening it now would fail, and be retried */
  /* (chmod does not stop root: the checks that rely on it are skipped then) */
  amilib_recover();
  chmod(path, 0644);
  CHECK(!amilib_recover_pending());                       /* dropped: the journal had gone */

  /* dead, and the database cannot be opened when recovery runs: it is tried again, RECOVER_TRIES (20)
  ** attempts in all, then left to the next opener */
  { int k;
    fresh(path);
    leaveWriting(base, path, "delete");
    amilib_reap(&gState, 1);
    chmod(path, 0);
    amilib_recover();
    CHECK(geteuid()==0 || amilib_recover_pending());      /* kept for the next call */
    chmod(path, 0644);
    amilib_recover();
    CHECK(!amilib_recover_pending());
    checkRecovered(path, "a retried recovery");
    fresh(path);
    leaveWriting(base, path, "delete");
    amilib_reap(&gState, 1);
    chmod(path, 0);
    for(k=0; k<19; k++) amilib_recover();
    CHECK(geteuid()==0 || amilib_recover_pending());      /* 19 attempts: one left */
    amilib_recover();
    CHECK(!amilib_recover_pending());                     /* the 20th: given up */
    chmod(path, 0644);
    { sqlite3 *o;
      CHECK(sqlite3_open(path, &o)==SQLITE_OK);
      CHECK(scalar(o, "SELECT count(*) FROM t")==10);     /* the next opener rolls it back */
      sqlite3_close(o); }
    checkRecovered(path, "recovery given up, then the next opener"); }

  /* dead, and its database deleted before recovery, the journal left: dropped at once, not retried */
  { char journal[80];
    snprintf(journal, sizeof(journal), "%s-journal", path);
    fresh(path);
    leaveWriting(base, path, "delete");
    amilib_reap(&gState, 1);
    unlink(path);
    amilib_recover();
    CHECK(!amilib_recover_pending());
    unlink(journal); }

  /* dead, PERSIST: the journal is kept but zeroed by the rollback, so it no longer counts */
  fresh(path);
  leaveWriting(base, path, "persist");
  amilib_reap(&gState, 1);
  amilib_recover();
  CHECK(gDestroyed==0);
  { sqlite3 *o; char journal[80];
    snprintf(journal, sizeof(journal), "%s-journal", path);
    CHECK(sqlite3_open(path, &o)==SQLITE_OK);
    CHECK(scalar(o, "SELECT count(*) FROM t")==10 && scalar(o, "PRAGMA integrity_check")==0);
    sqlite3_close(o); unlink(journal); }

  /* dead, a journal in memory: rolled back in memory, which runs no destructor */
  fresh(path);
  leaveWriting(base, path, "memory");
  amilib_reap(&gState, 1);
  amilib_recover();
  CHECK(gDestroyed==0);
  checkRecovered(path, "a journal in memory");

  /* dead, journal_mode=OFF: nothing can undo it, but its locks go and none of its code runs */
  fresh(path);
  leaveWriting(base, path, "off");
  amilib_reap(&gState, 1);
  amilib_recover();
  CHECK(gDestroyed==0);
  { sqlite3 *o;
    CHECK(sqlite3_open(path, &o)==SQLITE_OK);
    sqlite3_busy_timeout(o, 0);
    CHECK(sqlite3_exec(o, "INSERT INTO t VALUES(1)", 0, 0, 0)==SQLITE_OK);
    sqlite3_close(o); }

  unlink(path);
  printf(fails ? "track: FAILED %d\n" : "track: ok\n", fails);
  return fails != 0;
}
