/* A power cut in the middle of writing (tools/test-crash-on-amigaos.sh, Copperline's disk fault injection).
**
**     crash_test DB [SYNC]
**
** The same command runs at every boot. The first time (no RunProg:crash.phase yet) it writes: one
** transaction after another on DB, each adding one to a counter and one row to a log, with PRAGMA
** synchronous=SYNC (default EXTRA, as the script), and says in RunProg:write.log which ones SQLite reported committed.
** The disk is cut under it. After the reset it runs again and checks (RunProg:check.log): it waits for
** the volume to be validated (as a user would), then the database must open (rolling back what the cut
** interrupted), pass integrity_check, and have its counter equal to its rows; the script compares the
** rows with what was reported committed.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "sqlite3.h"
#include "version.h"

struct Library *SQLite3Base;

#define PHASE "RunProg:crash.phase"

static long scalar(sqlite3 *db, const char *sql)
{
  sqlite3_stmt *st; long v = -1;
  if( sqlite3_prepare_v2(db, sql, -1, &st, 0)==SQLITE_OK ){
    if( sqlite3_step(st)==SQLITE_ROW ) v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
  }
  return v;
}

static int writer(const char *path, const char *sync)
{
  FILE *log = fopen("RunProg:write.log", "w"), *ph;
  sqlite3 *db; int i, rc, fails = 0;
  char *sql;
  if( !log ) return 20;
  if( (ph = fopen(PHASE, "w")) ){ fputs("written\n", ph); fclose(ph); }
  if( (rc = sqlite3_open(path, &db))!=SQLITE_OK ){ fprintf(log, "open: %d\n", rc); fclose(log); return 20; }
  sql = sqlite3_mprintf("PRAGMA synchronous=%s; BEGIN; CREATE TABLE c(n); INSERT INTO c VALUES(0);"
                        " CREATE TABLE log(i INTEGER PRIMARY KEY, pad BLOB); COMMIT", sync);
  rc = sqlite3_exec(db, sql, 0, 0, 0);
  sqlite3_free(sql);
  fprintf(log, "setup %d synchronous %ld\n", rc, scalar(db, "PRAGMA synchronous")); fflush(log);
  for(i=1; fails<10; i++){
    sql = sqlite3_mprintf("BEGIN; UPDATE c SET n = n + 1; INSERT INTO log VALUES(%d, randomblob(%d)); COMMIT",
                          i, 100 + (i*37) % 1500);
    rc = sqlite3_exec(db, sql, 0, 0, 0);
    sqlite3_free(sql);
    if( rc==SQLITE_OK ){ fprintf(log, "committed %d\n", i); fails = 0; }
    else{
      fprintf(log, "failed %d: %d %s\n", i, rc, sqlite3_errmsg(db));
      sqlite3_exec(db, "ROLLBACK", 0, 0, 0);
      fails++;
      /* A commit can fail after it has landed: then it is neither reported nor tried again. */
      sql = sqlite3_mprintf("SELECT count(*) FROM log WHERE i=%d", i);
      if( scalar(db, sql)!=1 ) i--;
      else fprintf(log, "uncertain %d\n", i);
      sqlite3_free(sql);
    }
    fflush(log);
  }
  fprintf(log, "giving up\n"); fclose(log);
  for(;;) Delay(50);                            /* the disk has gone; wait for the reset */
}

/* After an unclean stop FFS validates the volume, and a write before it has finished gets a "not
** validated" requester. Wait for it, up to two minutes: a volume the validator could not repair stays
** "validating", which the script reports as the file system's failure, not SQLite's. */
static const char *waitValidated(const char *path)
{
  char vol[64]; const char *colon = strchr(path, ':');
  struct InfoData *id = AllocMem(sizeof(struct InfoData), MEMF_PUBLIC|MEMF_CLEAR);
  const char *state = "unknown";
  BPTR l;
  int i;
  if( !colon || colon - path >= (int)sizeof(vol) - 1 || !id ){ if( id ) FreeMem(id, sizeof(*id)); return state; }
  memcpy(vol, path, colon - path + 1); vol[colon - path + 1] = 0;
  for(i=0; i<120; i++){
    if( (l = Lock((STRPTR)vol, SHARED_LOCK)) ){
      int ok = Info(l, id);
      UnLock(l);
      if( ok && id->id_DiskState!=ID_VALIDATING ){ state = id->id_DiskState==ID_VALIDATED ? "validated" : "write-protected"; break; }
      state = "validating";
    }
    Delay(50);
  }
  FreeMem(id, sizeof(*id));
  return state;
}

static int checker(const char *path)
{
  FILE *log = fopen("RunProg:check.log", "w");
  sqlite3 *db; sqlite3_stmt *st = 0; int rc; long n, rows, last; BPTR l;
  const char *ic = "?", *vol;
  if( !log ) return 20;
  vol = waitValidated(path);
  fprintf(log, "volume: %s\n", vol); fflush(log);
  if( !(l = Lock((STRPTR)path, SHARED_LOCK)) && IoErr()==ERROR_OBJECT_NOT_FOUND ){   /* no database */
    fprintf(log, "check: integrity none; counter -1; rows -1; last -1\n"); fclose(log); return 0;
  }
  if( l ) UnLock(l);
  if( (rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, 0))!=SQLITE_OK ){   /* there, but not usable */
    fprintf(log, "error: open %s (%d)\ncheck: integrity unopenable; counter -1; rows -1; last -1\n", sqlite3_errmsg(db), rc);
    sqlite3_close(db); fclose(log); return 0;
  }
  n = scalar(db, "SELECT n FROM c");
  rows = scalar(db, "SELECT count(*) FROM log");
  last = scalar(db, "SELECT max(i) FROM log");
  if( sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &st, 0)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW ){
    ic = (const char *)sqlite3_column_text(st, 0);
  }else fprintf(log, "error: %s (%d)\n", sqlite3_errmsg(db), sqlite3_extended_errcode(db));
  /* counter, rows and last are -1 when the tables are not there (a cut before the setup committed) */
  fprintf(log, "check: integrity %s; counter %ld; rows %ld; last %ld\n", ic, n, rows, last);
  sqlite3_finalize(st);
  sqlite3_close(db);
  fclose(log);
  return 0;
}

int main(int argc, char **argv)
{
  BPTR l;
  int rc;
  if( argc < 2 ) return 10;
  if( !(SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) ) return 20;
  ((struct Process *)FindTask(0))->pr_WindowPtr = (APTR)-1;   /* a failing disk is an error, not a requester */
  if( (l = Lock((STRPTR)PHASE, SHARED_LOCK)) ){ UnLock(l); rc = checker(argv[1]); }
  else rc = writer(argv[1], argc > 2 ? argv[2] : "EXTRA");
  CloseLibrary(SQLite3Base);
  return rc;
}
