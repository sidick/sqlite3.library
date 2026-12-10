/* What the library refuses on purpose, seen through the generated header. Not part of
** the differential client, because stock SQLite allows all of it. */
#include <stdio.h>
#include "sqlite3.h"

static int fails;
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } }while(0)

int main(void)
{
  sqlite3 *db; int res = -1;
  CHECK(sqlite3_open(":memory:", &db)==SQLITE_OK);
  /* options that are read by name */
  CHECK(sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_FKEY, 1, &res)==SQLITE_OK && res==1);
  CHECK(sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, -1, &res)==SQLITE_OK);
  CHECK(sqlite3_db_config(db, SQLITE_DBCONFIG_LOOKASIDE, (void*)0, 1200, 20)==SQLITE_OK);
  /* SQLite would keep these pointers, into a client that may exit */
  CHECK(sqlite3_db_config(db, SQLITE_DBCONFIG_MAINDBNAME, "renamed")==SQLITE_MISUSE);
  { static char buf[4096];
    CHECK(sqlite3_db_config(db, SQLITE_DBCONFIG_LOOKASIDE, buf, 1200, 3)==SQLITE_MISUSE); }
  /* an option nobody has listed is refused, not guessed at */
  CHECK(sqlite3_db_config(db, 99999, 1, &res)==SQLITE_MISUSE);
  /* global configuration and shutdown belong to the library */
  CHECK(sqlite3_config(SQLITE_CONFIG_SINGLETHREAD)==SQLITE_MISUSE);
  CHECK(sqlite3_config(SQLITE_CONFIG_LOG, 0, 0)==SQLITE_MISUSE);
  CHECK(sqlite3_close(db)==SQLITE_OK);
  CHECK(sqlite3_shutdown()==SQLITE_OK);
  CHECK(sqlite3_initialize()==SQLITE_OK);   /* still usable after a client's shutdown */
  printf(fails ? "abi policy: FAILED %d\n" : "abi policy: ok\n", fails);
  return fails != 0;
}
