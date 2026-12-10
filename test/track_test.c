/* An opener that leaves connections open: reaping them rolls back what was in flight and
** releases the file, as an ordinary close would. Host build, over the real VFS. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "amilib.h"

static OpenerState gState;
OpenerState *amilib_state(void *base){ return base ? &gState : 0; }

static int fails;
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } }while(0)

int main(void)
{
  char path[64]; sqlite3 *a, *b, *other; sqlite3_stmt *st; int n = 0;
  extern int os_config(void);
  void *base = &gState;
  if( os_config()!=SQLITE_OK ) return 2;
  sprintf(path, "/tmp/track_%d.db", (int)getpid());
  unlink(path);

  CHECK(amilib_open(base, path, &a)==SQLITE_OK);
  CHECK(sqlite3_exec(a, "CREATE TABLE t(x); INSERT INTO t VALUES(1)", 0, 0, 0)==SQLITE_OK);
  /* a second database, closed properly: it must not be reaped twice */
  CHECK(amilib_open(base, ":memory:", &b)==SQLITE_OK);
  CHECK(amilib_close(base, b)==SQLITE_OK);
  /* the first is left in the middle of a write, with a statement unfinalized */
  CHECK(sqlite3_exec(a, "BEGIN; INSERT INTO t VALUES(2)", 0, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(a, "SELECT x FROM t", -1, &st, 0)==SQLITE_OK);
  CHECK(sqlite3_step(st)==SQLITE_ROW);

  /* another connection in the same library is held out */
  CHECK(sqlite3_open(path, &other)==SQLITE_OK);
  sqlite3_busy_timeout(other, 0);
  CHECK(sqlite3_exec(other, "INSERT INTO t VALUES(3)", 0, 0, 0)==SQLITE_BUSY);

  amilib_reap(&gState);
  CHECK(amilib_tracked(&gState)==0);

  CHECK(sqlite3_exec(other, "INSERT INTO t VALUES(3)", 0, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(other, "SELECT count(*), max(x) FROM t", -1, &st, 0)==SQLITE_OK);
  CHECK(sqlite3_step(st)==SQLITE_ROW);
  n = sqlite3_column_int(st, 0);
  CHECK(n==2 && sqlite3_column_int(st, 1)==3);   /* 1 and 3: the uncommitted 2 was rolled back */
  sqlite3_finalize(st);
  sqlite3_close(other);
  unlink(path);
  printf(fails ? "track: FAILED %d\n" : "track: ok\n", fails);
  return fails != 0;
}
