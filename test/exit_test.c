/*
** What happens when a program ends in the middle of a transaction. Run twice on the same directory:
**
**     exit_test <dir> crash    open, begin a write transaction, then leave with exit()
**     exit_test <dir> check    open again; the interrupted transaction must be gone and the file free
**
** "crash" releases its files at exit (amivfs_close_all) unless given a third argument, "leak", which
** shows what AmigaOS does on its own: nothing, so the database stays locked until reset.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <proto/dos.h>
#include "sqlite3.h"
#include "../src/osif.h"
#include "../src/amivfs.h"

static void bye(void){ amivfs_close_all(); }

/* Copperline ends the session the instant we return; let the file system flush first. */
static void settle(const char *path){
  BPTR l = Lock((STRPTR)path, SHARED_LOCK);
  if( l ){
    struct FileLock *fl = (struct FileLock *)BADDR(l);
    if( fl->fl_Task ) DoPkt(fl->fl_Task, ACTION_FLUSH, 0, 0, 0, 0, 0);
    UnLock(l);
  }
  Delay(150);
}

int main(int argc, char **argv){
  char path[300]; sqlite3 *db = 0; int rc, i; sqlite3_stmt *st; long n = -1;
  if( argc < 3 ) return 10;
  strcpy(path, argv[1]); AddPart((STRPTR)path, (STRPTR)"exit.db", sizeof(path));
  if( os_config() || sqlite3_initialize() ) return 20;
  rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, "amiga");
  if( !strcmp(argv[2], "crash") ){
    if( rc ){ printf("open failed %d\n", rc); return 10; }
    sqlite3_exec(db, "create table if not exists t(x); delete from t; insert into t values(1),(2),(3);", 0, 0, 0);
    sqlite3_exec(db, "pragma cache_size=3; begin immediate;", 0, 0, 0);
    for(i = 0; i < 300; i++) sqlite3_exec(db, "insert into t values(randomblob(200))", 0, 0, 0);
    printf("leaving in the middle of a transaction (%s)\n", argc > 3 ? "files NOT released" : "files released at exit");
    fflush(stdout);
    if( argc <= 3 ) atexit(bye);
    exit(0);
  }
  if( rc ){ printf("check: open failed with %d (%s)\n", rc, rc == SQLITE_BUSY ? "busy: the file is still held" : "?"); fflush(stdout); settle(argv[1]); return 10; }
  if( sqlite3_prepare_v2(db, "select count(*) from t", -1, &st, 0) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW ) n = sqlite3_column_int(st, 0);
  sqlite3_finalize(st);
  printf("check: %ld rows (expected 3); %s\n", n, n == 3 ? "the interrupted transaction was rolled back" : "WRONG");
  sqlite3_close(db);
  fflush(stdout);
  settle(argv[1]);
  return n == 3 ? 0 : 10;
}
