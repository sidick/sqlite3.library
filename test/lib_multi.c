/* Several programs, one database, through the one copy of sqlite3.library.
**
**     lib_multi run DB N K [crash]
**
** Starts N worker processes (this program, run again), each of which opens sqlite3.library for itself and does
** K write transactions on DB. With "crash", one extra process begins a write and exits without closing anything:
** its locks have to be found and released while the others are still working. At the end the counter must be
** N*K, every worker's rows must be there, and the file must pass an integrity check.
**
** The processes run with the Shell's default 4 KB stack, so the library's stack switch is in use throughout.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "sqlite3.h"
#include "version.h"

struct Library *SQLite3Base;

#ifndef WAIT_S
#define WAIT_S 300   /* how long the parent waits for the workers, in seconds */
#endif

static int worker(const char *path, int id, int k)
{
  sqlite3 *db; int i, rc, busy = 0; FILE *f; char name[40];
  sprintf(name, "RAM:w%d.log", id);
  f = fopen(name, "w");
  if( !(SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) ) return 20;
  if( sqlite3_open(path, &db)!=SQLITE_OK ){ CloseLibrary(SQLite3Base); return 21; }
  sqlite3_busy_timeout(db, 60000);
  for(i=0; i<k; i++){
    char *sql = sqlite3_mprintf("BEGIN IMMEDIATE; UPDATE c SET n = n + 1; INSERT INTO log VALUES(%d, %d); COMMIT", id, i);
    if( f ){ fprintf(f, "%d start\n", i); fflush(f); }
    rc = sqlite3_exec(db, sql, 0, 0, 0);
    sqlite3_free(sql);
    if( f ){ fprintf(f, "%d rc %d %s\n", i, rc, rc ? sqlite3_errmsg(db) : ""); fflush(f); }
    if( rc!=SQLITE_OK ){ busy++; sqlite3_exec(db, "ROLLBACK", 0, 0, 0); i--; if( busy>20 ) break; }
  }
  if( f ) fclose(f);
  {
    char *sql = sqlite3_mprintf("INSERT INTO done VALUES(%d, %d)", id, busy);
    rc = sqlite3_exec(db, sql, 0, 0, 0);
    sqlite3_free(sql);
  }
  sqlite3_close(db);
  CloseLibrary(SQLite3Base);
  return (rc==SQLITE_OK && busy<=20) ? 0 : 5;
}

/* Begins a write, then dies: no commit, no close, no CloseLibrary. It says in CRASH_FILE how that went,
** so the parent knows the write really was open when it died. */
#define CRASH_FILE "RAM:lib_multi.crash"
static int crasher(const char *path)
{
  sqlite3 *db; int rc = -1, rc2 = -1, open = 0; FILE *f;
  if( (SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) && sqlite3_open(path, &db)==SQLITE_OK ){
    sqlite3_busy_timeout(db, 60000);
    rc = sqlite3_exec(db, "BEGIN IMMEDIATE; INSERT INTO log VALUES(99, 99); UPDATE c SET n = n + 1000", 0, 0, 0);
    rc2 = sqlite3_exec(db, "INSERT INTO done VALUES(99, 0)", 0, 0, 0);   /* this one is part of the transaction too */
    open = !sqlite3_get_autocommit(db);
  }
  if( (f = fopen(CRASH_FILE, "w")) ){ fprintf(f, "%d %d %d\n", rc, rc2, open); fclose(f); }
  return 0;
}

static long scalar(sqlite3 *db, const char *sql)
{
  sqlite3_stmt *st; long v = -1;
  if( sqlite3_prepare_v2(db, sql, -1, &st, 0)==SQLITE_OK ){
    if( sqlite3_step(st)==SQLITE_ROW ) v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
  }
  return v;
}

/* The parent runs on a 4 KB stack too: its buffers are static. */
static char cmd[512];

static int spawn(const char *self, const char *args)
{
  BPTR nil = Open((STRPTR)"NIL:", MODE_NEWFILE), nil2 = Open((STRPTR)"NIL:", MODE_OLDFILE);
  if( (size_t)snprintf(cmd, sizeof cmd, "%s %s", self, args) >= sizeof cmd || !nil || !nil2
   || SystemTags((STRPTR)cmd, SYS_Asynch, TRUE, SYS_Input, (ULONG)nil2, SYS_Output, (ULONG)nil, TAG_DONE)==-1 ){
    if( nil ) Close(nil);
    if( nil2 ) Close(nil2);
    printf("cannot start: %s %s\n", self, args);
    return 0;
  }
  return 1;                                     /* the handles are the new process's now */
}

static char args[400];

int main(int argc, char **argv)
{
  sqlite3 *db; int n, k, i, crash, waited, started, ok = 1; long counter, rows, done, bad;
  if( argc >= 6 && !strcmp(argv[1], "worker") ) return worker(argv[2], atoi(argv[3]), atoi(argv[4]));
  if( argc >= 3 && !strcmp(argv[1], "crash") ) return crasher(argv[2]);
  if( argc < 5 || strcmp(argv[1], "run") ) return 10;
  n = atoi(argv[3]); k = atoi(argv[4]); crash = argc > 5;
  if( !(SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) ){ printf("cannot open sqlite3.library\n"); return 20; }
  DeleteFile((STRPTR)argv[2]);
  DeleteFile((STRPTR)CRASH_FILE);
  for(i=0; i<n; i++){ snprintf(args, sizeof args, "RAM:w%d.log", i); DeleteFile((STRPTR)args); }
  if( (i = sqlite3_open(argv[2], &db))!=SQLITE_OK ){
    printf("cannot open %s: %d\n", argv[2], i); sqlite3_close(db); CloseLibrary(SQLite3Base); return 21;
  }
  sqlite3_busy_timeout(db, 60000);
  if( sqlite3_exec(db, "CREATE TABLE c(n); INSERT INTO c VALUES(0); CREATE TABLE log(w, i); CREATE TABLE done(w, busy)", 0, 0, 0) ){
    printf("setup failed: %s\n", sqlite3_errmsg(db)); sqlite3_close(db); CloseLibrary(SQLite3Base); return 21;
  }
  if( crash ){                                  /* it goes first and dies holding the write lock */
    FILE *f; int rc = -1, rc2 = -1, open = 0;
    snprintf(args, sizeof args, "crash %s", argv[2]);
    if( !spawn(argv[0], args) ){ sqlite3_close(db); CloseLibrary(SQLite3Base); return 22; }
    for(waited=0; waited<WAIT_S*2; waited++){   /* until it has written all of it */
      int got = 0;
      if( (f = fopen(CRASH_FILE, "r")) ){ got = fscanf(f, "%d %d %d", &rc, &rc2, &open)==3; fclose(f); }
      if( got ) break;
      Delay(25);
    }
    printf("crashed process: begin %d, insert %d, transaction open %d (want 0 0 1)\n", rc, rc2, open);
    if( rc || rc2 || !open ) ok = 0;
  }
  for(started=0; started<n; started++){
    snprintf(args, sizeof args, "worker %s %d %d x", argv[2], started, k);
    if( !spawn(argv[0], args) ){ ok = 0; break; }
  }
  for(waited=0; waited<WAIT_S*2 && scalar(db, "SELECT count(*) FROM done WHERE w<99") < started; waited++) Delay(25);
  printf("waited %d.%d s\n", waited/2, waited%2*5);
  if( started<n ) printf("only %d of %d workers started\n", started, n);
  for(i=0; i<started; i++){
    char *q = sqlite3_mprintf("SELECT count(*) FROM log WHERE w=%d", i);
    long c = scalar(db, q);
    sqlite3_free(q);
    if( c!=k ){
      char name[40], line[200]; FILE *f;
      printf("worker %d: %ld of %d transactions; its log:\n", i, c, k);
      sprintf(name, "RAM:w%d.log", i);
      if( (f = fopen(name, "r")) ){ while( fgets(line, sizeof line, f) ) printf("  %s", line); fclose(f); }
    }
  }
  counter = scalar(db, "SELECT n FROM c");
  rows = scalar(db, "SELECT count(*) FROM log WHERE w<99");
  done = scalar(db, "SELECT count(*) FROM done WHERE w<99");
  bad = scalar(db, "SELECT count(*) FROM log WHERE w=99");
  printf("workers finished: %ld of %d; counter %ld (want %d); log rows %ld (want %d); rows from the crashed process %ld (want 0)\n",
         done, n, counter, n*k, rows, n*k, bad);
  { sqlite3_stmt *st; char *res = "?";
    if( sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &st, 0)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW ) res = (char*)sqlite3_column_text(st, 0);
    printf("integrity_check: %s\n", res);
    ok = ok && !strcmp(res, "ok");
    sqlite3_finalize(st); }
  ok = ok && done==n && counter==(long)n*k && rows==(long)n*k && bad==0;
  sqlite3_close(db);
  CloseLibrary(SQLite3Base);
  printf(ok ? "multi: ok\n" : "multi: FAILED\n");
  return ok ? 0 : 5;
}
