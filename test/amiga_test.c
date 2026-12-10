/*
** In-guest tests for the VFS on AmigaDOS: the Amiga counterpart of test/vfs_test.c, using real DOS
** locks and real processes. Run it on any volume:
**
**     amiga_test <dir> [fixturedir]
**
** <dir> must exist and be writable. fixturedir holds hotfix.db, hotfix.db-journal and
** hotfix.expect from `vfs_test --emit-hot` (default RunProg:, which is where copperline --run
** puts the program's directory).
**
** volamos does not enforce locks, so the outsider and process tests mean something only on real
** AmigaOS (Copperline). Everything else is meaningful in both.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <exec/semaphores.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "sqlite3.h"
#include "../src/osif.h"
#include "../src/amivfs.h"

static int nFail, nCheck;
#define CHECK(cond, ...) do{ nCheck++; if(!(cond)){ nFail++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } }while(0)

static char dir[200];
static char fixdir[200];

static char *P(const char *name){
  static char b[8][300]; static int i;
  i = (i + 1) & 7;
  strcpy(b[i], dir);
  AddPart((STRPTR)b[i], (STRPTR)name, sizeof(b[i]));
  return b[i];
}

#define RW (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE)

static sqlite3 *openDb(const char *name, int flags){
  sqlite3 *db = 0;
  int rc = sqlite3_open_v2(P(name), &db, flags, "amiga");
  if( rc ){ if( db ) sqlite3_close(db); return 0; }
  return db;
}
static int run(sqlite3 *db, const char *sql){ return sqlite3_exec(db, sql, 0, 0, 0); }
static long scalar(sqlite3 *db, const char *sql){
  sqlite3_stmt *st; long v = -1;
  if( sqlite3_prepare_v2(db, sql, -1, &st, 0) == SQLITE_OK ){
    if( sqlite3_step(st) == SQLITE_ROW ) v = (long)sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
  }
  return v;
}
static int integrity(sqlite3 *db){
  sqlite3_stmt *st; int ok = 0;
  if( sqlite3_prepare_v2(db, "pragma integrity_check", -1, &st, 0) == SQLITE_OK ){
    ok = sqlite3_step(st) == SQLITE_ROW && !strcmp((const char*)sqlite3_column_text(st, 0), "ok");
    sqlite3_finalize(st);
  }
  return ok;
}

/* ---- DOS helpers ---- */
static int exists(const char *path){ BPTR l = Lock((STRPTR)path, SHARED_LOCK); if( l ){ UnLock(l); return 1; } return IoErr() == ERROR_OBJECT_IN_USE; }
/* exists() for a volume that may not be mounted: with requesters off, so DOS does not ask anyone to insert it. */
static int volumeThere(const char *path){
  struct Process *me = (struct Process *)FindTask(0);
  APTR old = me->pr_WindowPtr; int r;
  me->pr_WindowPtr = (APTR)-1;
  r = exists(path);
  me->pr_WindowPtr = old;
  return r;
}
static int copyFile(const char *from, const char *to){
  BPTR a = Open((STRPTR)from, MODE_OLDFILE), b; static char buf[4096]; LONG n;
  if( !a ) return -1;
  b = Open((STRPTR)to, MODE_NEWFILE);
  if( !b ){ Close(a); return -1; }
  while( (n = Read(a, buf, sizeof(buf))) > 0 ) Write(b, buf, n);
  Close(a); Close(b); return 0;
}
static int countPrefix(const char *where, const char *prefix){
  BPTR l = Lock((STRPTR)where, SHARED_LOCK); struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0); int n = 0;
  if( l && fib && Examine(l, fib) ){
    while( ExNext(l, fib) ){
      const char *a = (const char*)fib->fib_FileName, *b = prefix;
      while( *b && ((*a | 32) == (*b | 32)) ){ a++; b++; }
      if( !*b ) n++;
    }
  }
  if( fib ) FreeDosObject(DOS_FIB, fib);
  if( l ) UnLock(l);
  return n;
}

/* ------------------------------------------------------------------ tests */

#define TRACE(m) do{ if( gTrace ){ printf("[%s]", m); fflush(stdout); } }while(0)
static int gTrace;

static void test_basic(void){
  sqlite3 *db; TRACE("open");
  db = openDb("basic.db", RW);
  CHECK(db != 0, "open"); TRACE("opened");
  { int rc = run(db, "create table t(a integer primary key, b text); insert into t values(1,'x'),(2,'y');");
    CHECK(rc == 0, "create: %d (%d) %s", rc, db ? sqlite3_extended_errcode(db) : -1, db ? sqlite3_errmsg(db) : "no db"); } TRACE("created");
  CHECK(scalar(db, "select count(*) from t") == 2, "count");
  CHECK(amivfs_open_files() == 1, "one file open: %d", amivfs_open_files());
  sqlite3_close(db);
  CHECK(amivfs_open_files() == 0, "all closed: %d", amivfs_open_files());
  db = openDb("basic.db", SQLITE_OPEN_READWRITE);
  CHECK(db && scalar(db, "select sum(a) from t") == 3, "reopen sees data");
  CHECK(db && integrity(db), "integrity");
  sqlite3_close(db);
  CHECK(!exists(P("basic.db-journal")), "no journal left behind");
}

static void test_two_connections(void){
  sqlite3 *a = openDb("two.db", RW), *b = openDb("two.db", RW);
  CHECK(a && b, "two connections");
  CHECK(amivfs_open_files() == 1, "they share one open file: %d", amivfs_open_files());
  run(a, "create table t(x); insert into t values(1);");
  CHECK(run(a, "begin") == 0 && scalar(a, "select count(*) from t") == 1, "a reads");
  CHECK(run(b, "begin immediate") == 0, "b takes the write lock while a reads");
  CHECK(run(b, "insert into t values(2)") == 0, "b writes");
  CHECK(scalar(a, "select count(*) from t") == 1, "a still sees the old state");
  sqlite3_busy_timeout(b, 0);
  CHECK(run(b, "commit") == SQLITE_BUSY, "commit is busy while a reads");
  { sqlite3 *c = openDb("two.db", SQLITE_OPEN_READWRITE);
    CHECK(c != 0, "third connection opens");
    if( c ){ sqlite3_busy_timeout(c, 0);
      CHECK(run(c, "select count(*) from t") == SQLITE_BUSY, "new reader refused while b waits at PENDING");
      sqlite3_close(c); } }
  CHECK(run(a, "commit") == 0, "a finishes reading");
  CHECK(run(b, "commit") == 0, "b can now commit");
  CHECK(scalar(a, "select count(*) from t") == 2, "a sees b's commit");
  CHECK(run(a, "begin immediate") == 0, "a writes");
  CHECK(run(b, "begin immediate") == SQLITE_BUSY, "b cannot also write");
  run(a, "rollback");
  CHECK(run(b, "begin immediate") == 0, "b can after a rolls back");
  run(b, "rollback");
  sqlite3_close(a); sqlite3_close(b);
  CHECK(amivfs_open_files() == 0, "closed");
}

/* Only means something where the file system enforces locks (real AmigaOS, not volamos). */
static void test_outsider(void){
  sqlite3 *db = openDb("out.db", RW), *x; BPTR l, other; int rc;
  run(db, "create table t(x); insert into t values(1);");
  SetIoErr(0); l = Lock((STRPTR)P("out.db"), SHARED_LOCK);
  CHECK(!l && IoErr() == ERROR_OBJECT_IN_USE, "an outsider cannot even share a file the library holds (%s, IoErr %ld)", l ? "granted" : "refused", (long)IoErr());
  if( l ) UnLock(l);
  SetIoErr(0); other = Open((STRPTR)P("out.db"), MODE_OLDFILE);
  CHECK(!other, "nor open it");
  if( other ) Close(other);
  CHECK(!DeleteFile((STRPTR)P("out.db")), "nor delete it");
  sqlite3_close(db);
  CHECK(exists(P("out.db")), "still there");

  l = Lock((STRPTR)P("out.db"), EXCLUSIVE_LOCK);                 /* an outsider holds it */
  x = 0; rc = sqlite3_open_v2(P("out.db"), &x, SQLITE_OPEN_READWRITE, "amiga");
  CHECK(rc == SQLITE_BUSY, "library open is busy, not 'unable to open': rc=%d", rc);
  if( x ) sqlite3_close(x);
  if( l ) UnLock(l);
  x = openDb("out.db", SQLITE_OPEN_READWRITE);
  CHECK(x != 0, "opens again once released");
  if( x ) sqlite3_close(x);

  l = Lock((STRPTR)P("out.db"), SHARED_LOCK);                    /* an outsider reading */
  x = openDb("out.db", SQLITE_OPEN_READONLY);
  CHECK(x && scalar(x, "select count(*) from t") == 1, "read-only open shares with an outsider's read");
  if( x ) sqlite3_close(x);
  x = 0; rc = sqlite3_open_v2(P("out.db"), &x, SQLITE_OPEN_READWRITE, "amiga");
  CHECK(rc == SQLITE_BUSY || (x && sqlite3_db_readonly(x, "main")), "read-write open is refused while an outsider reads: rc=%d", rc);
  if( x ) sqlite3_close(x);
  if( l ) UnLock(l);
}

static void test_identity(void){
  sqlite3 *a, *b = 0, *c = 0, *d = 0; BPTR dl, old, al; char up[300], viaAssign[80]; int i;
  a = openDb("Ident.db", RW);
  CHECK(a != 0, "open");
  run(a, "create table t(x)");
  /* relative to the current directory */
  dl = Lock((STRPTR)dir, SHARED_LOCK);
  old = CurrentDir(dl);
  sqlite3_open_v2("Ident.db", &b, SQLITE_OPEN_READWRITE, "amiga");
  CurrentDir(old); UnLock(dl);
  CHECK(b && amivfs_open_files() == 1, "a relative name is the same file: %d open", amivfs_open_files());
  /* different case */
  strcpy(up, P("IDENT.DB"));
  for(i = 0; up[i]; i++) if( up[i] >= 'a' && up[i] <= 'z' ) up[i] -= 32;
  sqlite3_open_v2(up, &c, SQLITE_OPEN_READWRITE, "amiga");
  CHECK(c && amivfs_open_files() == 1, "different case: %d open", amivfs_open_files());
  /* through an assign */
  al = Lock((STRPTR)dir, SHARED_LOCK);
  if( al && AssignLock((STRPTR)"SQLTESTDIR", al) ){
    strcpy(viaAssign, "SQLTESTDIR:Ident.db");
    sqlite3_open_v2(viaAssign, &d, SQLITE_OPEN_READWRITE, "amiga");
    CHECK(d && amivfs_open_files() == 1, "through an assign: %d open", amivfs_open_files());
    if( d ){ sqlite3_close(d); d = 0; }
    AssignLock((STRPTR)"SQLTESTDIR", 0);
  }else{
    if( al ) UnLock(al);
    printf("  (assign not available here, skipped)\n");
  }
  CHECK(c && scalar(c, "select count(*) from sqlite_master") == 1, "and it is the same data");
  sqlite3_close(a); sqlite3_close(b); sqlite3_close(c);
  CHECK(amivfs_open_files() == 0, "closed");
}

static void test_zero_fill(void){
  sqlite3_vfs *v = sqlite3_vfs_find("amiga");
  sqlite3_file *f = sqlite3_malloc(v->szOsFile); int out = 0, rc, i; static char buf[30000]; sqlite3_int64 sz; int nz;
  /* Dirty the disk first: PFS3 does not zero space handed to a file that grows, so a gap over
  ** freed blocks would show old data if the VFS left it to the file system. */
  rc = v->xOpen(v, P("dirty.dat"), f, RW | SQLITE_OPEN_MAIN_DB, &out);
  CHECK(rc == SQLITE_OK, "open");
  memset(buf, 0xA5, sizeof(buf));
  f->pMethods->xWrite(f, buf, sizeof(buf), 0);
  f->pMethods->xTruncate(f, 0);
  f->pMethods->xClose(f);
  v->xDelete(v, P("dirty.dat"), 0);
  rc = v->xOpen(v, P("zero.dat"), f, RW | SQLITE_OPEN_MAIN_DB, &out);
  CHECK(rc == SQLITE_OK, "open");
  rc = f->pMethods->xWrite(f, "tail", 4, 25000);
  CHECK(rc == SQLITE_OK, "write past the end");
  f->pMethods->xFileSize(f, &sz);
  CHECK(sz == 25004, "size is %ld", (long)sz);
  memset(buf, 0xFF, sizeof(buf));
  rc = f->pMethods->xRead(f, buf, 25000, 0);
  for(nz = 0, i = 0; i < 25000; i++) nz += buf[i] != 0;
  CHECK(rc == SQLITE_OK && nz == 0, "the gap reads as zeros (%d non-zero bytes)", nz);
  f->pMethods->xTruncate(f, 100);
  f->pMethods->xFileSize(f, &sz);
  CHECK(sz == 100, "truncated to %ld", (long)sz);
  f->pMethods->xTruncate(f, 20000);
  memset(buf, 0xFF, sizeof(buf));
  rc = f->pMethods->xRead(f, buf, 19900, 100);
  for(nz = 0, i = 0; i < 19900; i++) nz += buf[i] != 0;
  CHECK(rc == SQLITE_OK && nz == 0, "regrown space is zeros (%d non-zero bytes)", nz);
  rc = f->pMethods->xRead(f, buf, 100, 19950);
  CHECK(rc == SQLITE_IOERR_SHORT_READ, "read across the end is a short read: %d", rc);
  rc = f->pMethods->xWrite(f, "x", 1, 0x7fffffffL);
  CHECK(rc == SQLITE_FULL, "writing past the 2 GB limit is 'full': %d", rc);
  f->pMethods->xClose(f);
  sqlite3_free(f);
  v->xDelete(v, P("zero.dat"), 0);
  CHECK(amivfs_open_files() == 0, "closed");
}

static void test_hot_journal(void){
  sqlite3 *b; char from[300], expect[300]; BPTR ef; char num[16] = {0}; long want = -1;
  strcpy(from, fixdir); AddPart((STRPTR)from, (STRPTR)"hotfix.db", sizeof(from));
  strcpy(expect, fixdir); AddPart((STRPTR)expect, (STRPTR)"hotfix.expect", sizeof(expect));
  ef = Open((STRPTR)expect, MODE_OLDFILE);
  if( ef ){ Read(ef, num, sizeof(num) - 1); Close(ef); want = atol(num); }
  if( want < 0 || copyFile(from, P("hotcopy.db")) ){ printf("(fixture not found in %s, skipped) ", fixdir); return; }
  strcat(from, "-journal");
  CHECK(copyFile(from, P("hotcopy.db-journal")) == 0, "copy the journal");
  b = openDb("hotcopy.db", SQLITE_OPEN_READWRITE);
  CHECK(b != 0, "open the copy");
  CHECK(b && scalar(b, "select count(*) from t") == want, "recovery rolled back to the committed %ld rows", want);
  CHECK(b && scalar(b, "select count(*) from t where b='changed'") == 0, "and undid the update");
  CHECK(b && integrity(b), "integrity after recovery");
  sqlite3_close(b);
  CHECK(!exists(P("hotcopy.db-journal")), "the journal is gone after recovery");
}

static sqlite3 *gVictim;
static void reapVictim(void){ if( gVictim ){ sqlite3 *v = gVictim; gVictim = 0; sqlite3_close(v); } }

static void test_dead_client(void){
  sqlite3 *a = openDb("dead.db", RW), *b = openDb("dead.db", RW);
  run(a, "create table t(x); insert into t values(1);");
  run(a, "begin immediate"); run(a, "insert into t values(2)");
  sqlite3_busy_timeout(b, 0);
  CHECK(run(b, "begin immediate") == SQLITE_BUSY, "b is refused while a holds the write lock");
  gVictim = a;
  amivfs_set_reaper(reapVictim);
  CHECK(run(b, "begin immediate") == 0, "after the reaper closes a's connection, b gets the lock");
  CHECK(run(b, "insert into t values(3)") == 0 && run(b, "commit") == 0, "b writes");
  CHECK(scalar(b, "select count(*) from t") == 2, "a's uncommitted row is gone, b's is in");
  CHECK(integrity(b), "integrity");
  amivfs_set_reaper(0);
  sqlite3_close(b);
}

static void test_readonly(void){
  sqlite3 *a = openDb("ro.db", RW), *b; int rc;
  run(a, "create table t(x); insert into t values(1);"); sqlite3_close(a);
  SetProtection((STRPTR)P("ro.db"), FIBF_WRITE);              /* the write bit set means "not writable" */
  b = openDb("ro.db", SQLITE_OPEN_READWRITE);
  CHECK(b != 0, "a write-protected file still opens (falls back to read-only)");
  CHECK(b && sqlite3_db_readonly(b, "main") == 1, "and is reported read-only");
  CHECK(b && scalar(b, "select count(*) from t") == 1, "reads work");
  rc = b ? run(b, "insert into t values(2)") : -1;
  CHECK(rc == SQLITE_READONLY, "writes are refused: %d", rc);
  sqlite3_close(b);
  /* the same when another connection already holds the file read-only: it must not matter */
  { sqlite3 *c = openDb("ro.db", SQLITE_OPEN_READONLY), *d = openDb("ro.db", SQLITE_OPEN_READWRITE);
    CHECK(c && d, "both open");
    CHECK(d && sqlite3_db_readonly(d, "main") == 1, "a read-write open alongside a read-only one still falls back to read-only");
    if( d ) CHECK(run(d, "insert into t values(2)") == SQLITE_READONLY, "and its writes are refused");
    if( c ) sqlite3_close(c);
    if( d ) sqlite3_close(d); }
  /* and a write-capable open alongside a read-only one upgrades the shared handle in place */
  SetProtection((STRPTR)P("ro.db"), 0);
  { sqlite3 *c = openDb("ro.db", SQLITE_OPEN_READONLY), *d = openDb("ro.db", SQLITE_OPEN_READWRITE);
    CHECK(c && d, "both open (upgrade)");
    CHECK(d && run(d, "insert into t values(3)") == 0, "the upgraded connection can write");
    CHECK(c && scalar(c, "select count(*) from t") == 2, "and the reader sees it");
    if( c ) sqlite3_close(c);
    if( d ) sqlite3_close(d); }
}

static void test_temp_files(void){
  const char *td = volumeThere("T:") ? "T:" : "RAM:";
  int before = countPrefix(td, "sqlite_"), i; sqlite3 *a = openDb("temp.db", RW);
  run(a, "pragma temp_store=file; pragma cache_size=10; create table t(x); begin;");
  for(i = 0; i < 2000; i++) run(a, "insert into t values(randomblob(100))");
  run(a, "commit");
  CHECK(scalar(a, "select count(*) from (select x from t order by x)") == 2000, "sort through temp storage");
  run(a, "begin"); run(a, "update t set x = randomblob(100)");
  run(a, "savepoint s; delete from t where rowid%2=0; rollback to s; release s; commit");
  sqlite3_close(a);
  CHECK(countPrefix(td, "sqlite_") == before, "no temporary files left behind in %s: %d -> %d", td, before, countPrefix(td, "sqlite_"));
}

/* ---- several processes, each with its own connection: bank transfers must never lose a cent ---- */
#define NACCT 20
#define NWORK 4
static struct SignalSemaphore gSem;
static int gStarted, gDone, gBad;
static char gStressDb[300];

static void worker(void){
  sqlite3 *db = 0; int me, i, done = 0, bad = 0; unsigned long seed;
  ObtainSemaphore(&gSem); me = gStarted++; ReleaseSemaphore(&gSem);
  seed = 12345UL + me * 7919UL;
  if( sqlite3_open_v2(gStressDb, &db, SQLITE_OPEN_READWRITE, "amiga") ){ sqlite3_close(db); bad = 1; }
  else{
    sqlite3_busy_timeout(db, 20000);
    for(i = 0; i < 60 && !bad; i++){
      int from, to, amt;
      seed = seed * 1103515245UL + 12345UL; from = (seed >> 8) % NACCT;
      seed = seed * 1103515245UL + 12345UL; to = (seed >> 8) % NACCT;
      seed = seed * 1103515245UL + 12345UL; amt = 1 + (seed >> 8) % 10;
      if( i % 5 == 0 ){
        if( scalar(db, "select sum(bal) from acct") != 1000L * NACCT ) bad = 2;       /* never a torn transfer */
      }else{
        char sql[200];
        if( run(db, "begin immediate") ) continue;
        sprintf(sql, "update acct set bal=bal-%d where id=%d; update acct set bal=bal+%d where id=%d;", amt, from, amt, to);
        if( run(db, sql) == 0 && run(db, "commit") == 0 ) done++; else run(db, "rollback");
      }
    }
    sqlite3_close(db);
    if( !bad && !done ) bad = 3;
  }
  ObtainSemaphore(&gSem); gDone++; if( bad ) gBad = bad; ReleaseSemaphore(&gSem);
}

static void test_processes(void){
  sqlite3 *db = openDb("stress.db", RW); int i, waited = 0;
  run(db, "create table acct(id integer primary key, bal integer);");
  for(i = 0; i < NACCT; i++){ char s[100]; sprintf(s, "insert into acct values(%d, 1000)", i); run(db, s); }
  strcpy(gStressDb, P("stress.db"));
  InitSemaphore(&gSem); gStarted = gDone = gBad = 0;
  for(i = 0; i < NWORK; i++){
    struct Process *p = CreateNewProcTags(NP_Entry, (ULONG)worker, NP_StackSize, 32768, NP_Name, (ULONG)"sqlite worker", TAG_DONE);
    CHECK(p != 0, "start worker %d", i);
  }
  while( waited < 180 * 50 ){                                  /* up to three minutes */
    int d; ObtainSemaphore(&gSem); d = gDone; ReleaseSemaphore(&gSem);
    if( d >= NWORK ) break;
    Delay(25); waited += 25;
  }
  CHECK(gDone == NWORK, "all workers finished (%d of %d)", gDone, NWORK);
  CHECK(gBad == 0, "no worker saw an error or a torn transfer (code %d)", gBad);
  CHECK(scalar(db, "select sum(bal) from acct") == 1000L * NACCT, "total preserved");
  CHECK(integrity(db), "integrity after stress");
  sqlite3_close(db);
  CHECK(amivfs_open_files() == 0, "no open files left: %d", amivfs_open_files());
}

/* Tests leave their databases behind, which fills a floppy; remove what they made. */
static void cleanup(void){
  static const char *names[] = { "basic.db", "two.db", "out.db", "Ident.db", "dirty.dat", "zero.dat", "hotcopy.db",
    "dead.db", "ro.db", "temp.db", "stress.db", 0 };
  int i; char journal[300];
  SetProtection((STRPTR)P("ro.db"), 0);
  for(i = 0; names[i]; i++){
    DeleteFile((STRPTR)P(names[i]));
    strcpy(journal, P(names[i])); strcat(journal, "-journal"); DeleteFile((STRPTR)journal);
  }
}

static const char *gOnly;           /* run only tests whose name contains this */
/* Copperline ends the session the moment this program returns, and file systems write lazily, so
** a volume could be left needing validation for the next session. Ask the file system to flush and
** give it a moment. */
static void settleVolume(const char *path){
  BPTR l = Lock((STRPTR)path, SHARED_LOCK);
  if( l ){
    struct FileLock *fl = (struct FileLock *)BADDR(l);
    if( fl->fl_Task ) DoPkt(fl->fl_Task, ACTION_FLUSH, 0, 0, 0, 0, 0);
    UnLock(l);
  }
  Delay(150);                                    /* three seconds */
}

#define RUN(t) do{ if( !gOnly || strstr(#t, gOnly) ){ int f0 = nFail; printf("  %-18s", #t); fflush(stdout); t(); cleanup(); printf("%s\n", nFail == f0 ? "ok" : "FAILED"); } }while(0)

int main(int argc, char **argv){
  if( argc < 2 ){ printf("usage: amiga_test <dir> [fixturedir]\n"); return 10; }
  strcpy(dir, argv[1]);
  strcpy(fixdir, argc > 2 ? argv[2] : "RunProg:");
  if( argc > 3 && !freopen(argv[3], "w", stdout) ) return 10;
  if( argc > 4 && strcmp(argv[4], "all") ) gOnly = argv[4];
  gTrace = argc > 5;
  { int rc = os_config();
    if( rc != SQLITE_OK ){ printf("os_config failed: %d\n", rc); fflush(stdout); return 20; }
    rc = sqlite3_initialize();
    if( rc != SQLITE_OK ){ printf("sqlite3_initialize failed: %d\n", rc); fflush(stdout); return 20; } }
  printf("SQLite %s, VFS 'amiga', test directory %s\n", sqlite3_libversion(), dir);
  RUN(test_basic); RUN(test_two_connections); RUN(test_outsider); RUN(test_identity); RUN(test_zero_fill);
  RUN(test_hot_journal); RUN(test_dead_client); RUN(test_readonly); RUN(test_temp_files); RUN(test_processes);
  settleVolume(dir);
  printf("%d checks, %d failures\n", nCheck, nFail);
  sqlite3_shutdown();
  fflush(stdout);
  return nFail ? 10 : 0;
}
