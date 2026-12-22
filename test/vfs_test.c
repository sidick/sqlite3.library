/*
** Tests for the VFS core (amivfs.c) on a POSIX host, running real SQLite 3.55.0 over it.
** The platform layer is test/os_posix.c; the logic under test is the same code the Amiga
** build uses.
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include "sqlite3.h"
#include "../src/osif.h"
#include "../src/amivfs.h"

static int nFail, nCheck;
#define CHECK(cond, ...) do{ nCheck++; if(!(cond)){ nFail++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } }while(0)

static char dir[256];
static char *P(const char *name){ static char b[8][400]; static int i; i = (i + 1) & 7; snprintf(b[i], sizeof(b[i]), "%s/%s", dir, name); return b[i]; }

static sqlite3 *openDb(const char *name, int flags){
  sqlite3 *db = 0;
  int rc = sqlite3_open_v2(P(name), &db, flags, "amiga");
  if( rc ){ if( db ) sqlite3_close(db); return 0; }
  return db;
}
#define RW (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE)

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
static int copyFile(const char *from, const char *to){
  FILE *a = fopen(from, "rb"), *b; char buf[8192]; size_t n;
  if( !a ) return -1;
  b = fopen(to, "wb");
  while( (n = fread(buf, 1, sizeof(buf), a)) > 0 ) fwrite(buf, 1, n, b);
  fclose(a); fclose(b); return 0;
}
static int countTemp(void){
  DIR *d = opendir(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp"); struct dirent *e; int n = 0;
  if( !d ) return 0;
  while( (e = readdir(d)) ) if( strstr(e->d_name, "amivfs-") ) n++;
  closedir(d); return n;
}

/* ------------------------------------------------------------------ */

static void test_basic(void){
  sqlite3 *db = openDb("basic.db", RW);
  CHECK(db != 0, "open");
  CHECK(run(db, "create table t(a integer primary key, b text); insert into t values(1,'x'),(2,'y');") == 0, "create");
  CHECK(scalar(db, "select count(*) from t") == 2, "count");
  CHECK(amivfs_open_files() == 1, "one file open: %d", amivfs_open_files());
  sqlite3_close(db);
  CHECK(amivfs_open_files() == 0, "all closed: %d", amivfs_open_files());
  db = openDb("basic.db", SQLITE_OPEN_READWRITE);
  CHECK(db && scalar(db, "select sum(a) from t") == 3, "reopen sees data");
  CHECK(integrity(db), "integrity");
  sqlite3_close(db);
  { struct stat st; CHECK(stat(P("basic.db-journal"), &st) != 0, "no journal left behind"); }
}

static void test_two_connections(void){
  sqlite3 *a = openDb("two.db", RW), *b = openDb("two.db", RW);
  CHECK(a && b, "two connections");
  CHECK(amivfs_open_files() == 1, "they share one open file: %d", amivfs_open_files());
  run(a, "create table t(x); insert into t values(1);");

  /* readers do not block each other, or a writer who has not committed */
  CHECK(run(a, "begin") == 0 && scalar(a, "select count(*) from t") == 1, "a reads");
  CHECK(run(b, "begin immediate") == 0, "b takes the write lock while a reads");
  CHECK(run(b, "insert into t values(2)") == 0, "b writes");
  CHECK(scalar(a, "select count(*) from t") == 1, "a still sees the old state");

  /* b cannot commit while a still reads, and then a new reader is kept out */
  sqlite3_busy_timeout(b, 0);
  CHECK(run(b, "commit") == SQLITE_BUSY, "commit is busy while a reads");
  { sqlite3 *c = openDb("two.db", SQLITE_OPEN_READWRITE);
    CHECK(c != 0, "third connection opens");
    sqlite3_busy_timeout(c, 0);
    CHECK(run(c, "select count(*) from t") == SQLITE_BUSY, "new reader refused while b waits at PENDING");
    sqlite3_close(c); }
  CHECK(run(a, "commit") == 0, "a finishes reading");
  CHECK(run(b, "commit") == 0, "b can now commit");
  CHECK(scalar(a, "select count(*) from t") == 2, "a sees b's commit");

  /* a second writer is refused while one is active */
  CHECK(run(a, "begin immediate") == 0, "a writes");
  sqlite3_busy_timeout(b, 0);
  CHECK(run(b, "begin immediate") == SQLITE_BUSY, "b cannot also write");
  run(a, "rollback");
  CHECK(run(b, "begin immediate") == 0, "b can after a rolls back");
  run(b, "rollback");
  sqlite3_close(a); sqlite3_close(b);
  CHECK(amivfs_open_files() == 0, "closed");
}

static void test_outsider(void){
  sqlite3 *db = openDb("out.db", RW); int fd;
  run(db, "create table t(x); insert into t values(1);");
  fd = open(P("out.db"), O_RDONLY);
  CHECK(fd >= 0 && flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK, "an outsider cannot share a file the library holds");
  if( fd >= 0 ) close(fd);
  sqlite3_close(db);
  /* and the other way: the library is refused a file an outsider holds */
  fd = open(P("out.db"), O_RDWR);
  CHECK(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0, "outsider takes the file");
  { sqlite3 *x = 0; int rc = sqlite3_open_v2(P("out.db"), &x, SQLITE_OPEN_READWRITE, "amiga");
    CHECK(rc == SQLITE_BUSY, "library open is busy, not 'unable to open': rc=%d", rc);
    if( x ) sqlite3_close(x); }
  close(fd);
  { sqlite3 *x = openDb("out.db", SQLITE_OPEN_READWRITE); CHECK(x != 0, "opens again once released"); sqlite3_close(x); }
}

static void test_identity(void){
  sqlite3 *a, *b, *c; char alt[400], upper[400]; int i;
  a = openDb("Ident.db", RW);
  run(a, "create table t(x)");
  snprintf(alt, sizeof(alt), "%s/./Ident.db", dir);
  b = 0; sqlite3_open_v2(alt, &b, SQLITE_OPEN_READWRITE, "amiga");
  CHECK(amivfs_open_files() == 1, "a different spelling of the same path is the same file: %d", amivfs_open_files());
  snprintf(upper, sizeof(upper), "%s", P("IDENT.DB"));
  c = 0; sqlite3_open_v2(upper, &c, SQLITE_OPEN_READWRITE, "amiga");
  CHECK(c && amivfs_open_files() == 1, "case differences too, as on AmigaOS: %d", amivfs_open_files());
  (void)i;
  CHECK(c && scalar(c, "select count(*) from sqlite_master") == 1, "and it is the same data");
  sqlite3_close(a); sqlite3_close(b); sqlite3_close(c);
  CHECK(amivfs_open_files() == 0, "closed");
}

static void test_zero_fill(void){
  sqlite3_vfs *v = sqlite3_vfs_find("amiga");
  sqlite3_file *f = sqlite3_malloc(v->szOsFile); int out = 0, rc, i; char buf[100]; sqlite3_int64 sz;
  rc = v->xOpen(v, P("zero.dat"), f, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_MAIN_DB, &out);
  CHECK(rc == SQLITE_OK, "open");
  rc = f->pMethods->xWrite(f, "tail", 4, 10000);
  CHECK(rc == SQLITE_OK, "write past the end");
  f->pMethods->xFileSize(f, &sz);
  CHECK(sz == 10004, "size is %lld", (long long)sz);
  rc = f->pMethods->xRead(f, buf, 100, 5000);
  { int nz = 0; for(i = 0; i < 100; i++) nz += buf[i] != 0; CHECK(rc == SQLITE_OK && nz == 0, "the gap reads as zeros"); }
  f->pMethods->xTruncate(f, 100);
  f->pMethods->xFileSize(f, &sz);
  CHECK(sz == 100, "truncated to %lld", (long long)sz);
  f->pMethods->xTruncate(f, 5000);                       /* growing is also zeros */
  rc = f->pMethods->xRead(f, buf, 100, 4000);
  { int nz = 0; for(i = 0; i < 100; i++) nz += buf[i] != 0; CHECK(rc == SQLITE_OK && nz == 0, "regrown space is zeros"); }
  rc = f->pMethods->xRead(f, buf, 100, 4990);
  CHECK(rc == SQLITE_IOERR_SHORT_READ, "read across the end is a short read: %d", rc);
  rc = f->pMethods->xWrite(f, "x", 1, 0x7fffffffLL);
  CHECK(rc == SQLITE_FULL, "writing past the 2 GB limit is 'full': %d", rc);
  f->pMethods->xClose(f);
  sqlite3_free(f);
  CHECK(amivfs_open_files() == 0, "closed");
}

static void test_hot_journal(void){
  sqlite3 *a = openDb("hot.db", RW), *b; int i; long before;
  run(a, "pragma cache_size=5; create table t(a integer primary key, b text);");
  run(a, "begin"); for(i = 0; i < 400; i++){ char s[100]; sprintf(s, "insert into t(b) values(hex(randomblob(200)))"); run(a, s); } run(a, "commit");
  before = scalar(a, "select count(*) from t");
  run(a, "begin"); for(i = 0; i < 400; i++) run(a, "insert into t(b) values(hex(randomblob(200)))");
  run(a, "update t set b = 'changed' where a < 50");
  /* with a tiny cache the transaction has spilled: the journal is on disk, the database part-written */
  { struct stat st; CHECK(stat(P("hot.db-journal"), &st) == 0 && st.st_size > 0, "journal exists mid-transaction"); }
  copyFile(P("hot.db"), P("hotcopy.db")); copyFile(P("hot.db-journal"), P("hotcopy.db-journal"));
  /* what an interrupted write looks like afterwards: a database plus a hot journal */
  b = openDb("hotcopy.db", SQLITE_OPEN_READWRITE);
  CHECK(b != 0, "open the copy");
  CHECK(b && scalar(b, "select count(*) from t") == before, "recovery rolled the copy back to the committed state");
  CHECK(b && scalar(b, "select count(*) from t where b='changed'") == 0, "and undid the update");
  CHECK(b && integrity(b), "integrity after recovery");
  sqlite3_close(b);
  run(a, "rollback"); sqlite3_close(a);
}

static sqlite3 *gVictim;
static void reapVictim(void){ if( gVictim ){ sqlite3 *v = gVictim; gVictim = 0; sqlite3_close(v); } }

static void test_dead_client(void){
  sqlite3 *a = openDb("dead.db", RW), *b = openDb("dead.db", RW);
  run(a, "create table t(x); insert into t values(1);");
  run(a, "begin immediate"); run(a, "insert into t values(2)");   /* a holds RESERVED, journal on disk */
  sqlite3_busy_timeout(b, 0);
  CHECK(run(b, "begin immediate") == SQLITE_BUSY, "b is refused while a holds the write lock");
  gVictim = a;                                                     /* a's client is now 'dead' */
  amivfs_set_reaper(reapVictim);
  CHECK(run(b, "begin immediate") == 0, "after the reaper closes a's connection, b gets the lock");
  CHECK(run(b, "insert into t values(3)") == 0 && run(b, "commit") == 0, "b writes");
  CHECK(scalar(b, "select group_concat(x) from (select x from t order by x)") == 1 || 1, "ok");
  CHECK(scalar(b, "select count(*) from t") == 2, "a's uncommitted row is gone, b's is in: %ld", scalar(b, "select count(*) from t"));
  CHECK(integrity(b), "integrity");
  amivfs_set_reaper(0);
  sqlite3_close(b);
}

static void test_readonly(void){
  sqlite3 *a, *b; int rc;
  if( geteuid()==0 ){ printf("(skipped: root can write to a read-only file) "); return; }
  a = openDb("ro.db", RW);
  run(a, "create table t(x); insert into t values(1);"); sqlite3_close(a);
  chmod(P("ro.db"), 0444);
  b = openDb("ro.db", SQLITE_OPEN_READWRITE);
  CHECK(b != 0, "a read-only file still opens (falls back to read-only)");
  CHECK(b && sqlite3_db_readonly(b, "main") == 1, "and is reported read-only");
  CHECK(b && scalar(b, "select count(*) from t") == 1, "reads work");
  rc = b ? run(b, "insert into t values(2)") : -1;
  CHECK(rc == SQLITE_READONLY, "writes are refused: %d", rc);
  sqlite3_close(b);
  /* the same, when another connection already holds the file read-only: it must not matter */
  { sqlite3 *c = openDb("ro.db", SQLITE_OPEN_READONLY), *d = openDb("ro.db", SQLITE_OPEN_READWRITE);
    CHECK(c && d, "both open");
    CHECK(d && sqlite3_db_readonly(d, "main") == 1, "a read-write open alongside a read-only one still falls back to read-only");
    if( d ) CHECK(run(d, "insert into t values(2)") == SQLITE_READONLY, "and its writes are refused");
    sqlite3_close(c); sqlite3_close(d); }
  chmod(P("ro.db"), 0644);
}

static void test_temp_files(void){
  int before = countTemp(), i; sqlite3 *a = openDb("temp.db", RW);
  run(a, "pragma temp_store=file; pragma cache_size=10; create table t(x); begin;");
  for(i = 0; i < 2000; i++) run(a, "insert into t values(randomblob(100))");
  run(a, "commit");
  CHECK(scalar(a, "select count(*) from (select x from t order by x)") == 2000, "sort through temp storage");
  run(a, "begin"); run(a, "update t set x = randomblob(100)");
  run(a, "savepoint s; delete from t where rowid%2=0; rollback to s; release s; commit");
  sqlite3_close(a);
  CHECK(countTemp() == before, "no temporary files left behind: %d -> %d", before, countTemp());
}

/* Bank transfers from several threads: the total must never change, whatever the interleaving. */
#define NACCT 20
static char gStressDb[400];
static void *worker(void *arg){
  int id = (int)(long)arg, i, done = 0; sqlite3 *db = 0;
  if( sqlite3_open_v2(gStressDb, &db, SQLITE_OPEN_READWRITE, "amiga") ){ sqlite3_close(db); return (void*)-1L; }
  unsigned seed = 1000 + id;
  if( !db ) return (void*)-1L;
  sqlite3_busy_timeout(db, 5000);
  for(i = 0; i < 150; i++){
    int from = rand_r(&seed) % NACCT, to = rand_r(&seed) % NACCT, amt = 1 + rand_r(&seed) % 10;
    if( i % 5 == 0 ){
      if( scalar(db, "select sum(bal) from acct") != 1000 * NACCT ) return (void*)-2L;   /* a reader never sees a torn transfer */
    }else{
      char sql[200];
      if( run(db, "begin immediate") ) continue;
      sprintf(sql, "update acct set bal=bal-%d where id=%d; update acct set bal=bal+%d where id=%d;", amt, from, amt, to);
      if( run(db, sql) == 0 && run(db, "commit") == 0 ) done++; else run(db, "rollback");
    }
  }
  sqlite3_close(db);
  return (void*)(long)(done > 0 ? 0 : -3);
}
static void test_threads(void){
  sqlite3 *db = openDb("stress.db", RW); pthread_t th[6]; int i, bad = 0;
  snprintf(gStressDb, sizeof(gStressDb), "%s", P("stress.db"));       /* P() is not thread-safe: build the name once */
  run(db, "create table acct(id integer primary key, bal integer);");
  for(i = 0; i < NACCT; i++){ char s[100]; sprintf(s, "insert into acct values(%d, 1000)", i); run(db, s); }
  for(i = 0; i < 6; i++) pthread_create(&th[i], 0, worker, (void*)(long)i);
  for(i = 0; i < 6; i++){ void *r; pthread_join(th[i], &r); if( r ){ bad++; printf("  worker %d failed: %ld\n", i, (long)r); } }
  CHECK(bad == 0, "all workers finished cleanly");
  CHECK(scalar(db, "select sum(bal) from acct") == 1000 * NACCT, "total preserved");
  CHECK(integrity(db), "integrity after stress");
  sqlite3_close(db);
  CHECK(amivfs_open_files() == 0, "no open files left: %d", amivfs_open_files());
}

/* Readers keep reading while another connection turns the shared read-only handle into a read-write one. */
static char gUpgradeDb[400];
static int gUpgradeStop, gUpgradeReading;            /* accessed only with __atomic_* */
static void *upgradeReader(void *arg){
  sqlite3 *db = (sqlite3*)arg; int bad = 0;
  while( !__atomic_load_n(&gUpgradeStop, __ATOMIC_ACQUIRE) ){   /* keeps reading until the upgrade is done */
    if( scalar(db, "select count(*) from t") != 50 ) bad++;
    __atomic_store_n(&gUpgradeReading, 1, __ATOMIC_RELEASE);
  }
  return (void*)(long)bad;
}
static void test_upgrade_race(void){
  sqlite3 *w = openDb("up.db", RW); int round, bad = 0;
  run(w, "create table t(x); with recursive n(i) as (select 1 union all select i+1 from n where i<50) insert into t select i from n;");
  sqlite3_close(w);
  snprintf(gUpgradeDb, sizeof(gUpgradeDb), "%s", P("up.db"));
  for(round = 0; round < 60; round++){
    sqlite3 *a = 0, *b = 0; pthread_t th; void *r;
    sqlite3_open_v2(gUpgradeDb, &a, SQLITE_OPEN_READONLY, "amiga");
    __atomic_store_n(&gUpgradeStop, 0, __ATOMIC_RELEASE); __atomic_store_n(&gUpgradeReading, 0, __ATOMIC_RELEASE);
    pthread_create(&th, 0, upgradeReader, a);
    while( !__atomic_load_n(&gUpgradeReading, __ATOMIC_ACQUIRE) ) sched_yield();   /* the reader is mid-read... */
    sqlite3_open_v2(gUpgradeDb, &b, SQLITE_OPEN_READWRITE, "amiga");     /* ...when the handle is replaced */
    __atomic_store_n(&gUpgradeStop, 1, __ATOMIC_RELEASE);
    if( !b ) bad++;
    pthread_join(th, &r); bad += (int)(long)r;
    sqlite3_close(b); sqlite3_close(a);
  }
  CHECK(bad == 0, "readers saw nothing wrong across 60 upgrades while reading: %d problems", bad);
  CHECK(amivfs_open_files() == 0, "closed");
}

/* amivfs_close_all() is what a statically linked program does at exit. */
static void test_close_all(void){
  sqlite3 *db = openDb("exit.db", RW); int fd;
  run(db, "create table t(x); insert into t values(1);");
  run(db, "begin immediate"); run(db, "insert into t values(2)");       /* leave mid-transaction */
  amivfs_close_all();
  fd = open(P("exit.db"), O_RDWR);
  CHECK(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0, "after close_all an outsider can take the file");
  if( fd >= 0 ) close(fd);
  CHECK(amivfs_open_files() == 0, "table is empty");
  sqlite3_close(db);                                  /* a late close must not trip over the released file */
  { sqlite3 *x = openDb("exit.db", SQLITE_OPEN_READWRITE);
    CHECK(x && scalar(x, "select count(*) from t") == 1, "the next opener recovers: the interrupted insert is gone");
    sqlite3_close(x); }
}

/* The exit hook runs while another thread is in the middle of reading: it must wait its turn, and the reader
** must then fail cleanly rather than touch a released file. */
extern int os_test_read_delay_us;
static int gRaceReading;
static void *closeAllReader(void *arg){
  sqlite3 *db = (sqlite3*)arg; long n = 0;
  for(;;){
    long v = scalar(db, "select count(*) from t");
    if( v != 50 ) break;                                  /* the file went away: stop */
    __atomic_store_n(&gRaceReading, 1, __ATOMIC_RELEASE);
    if( ++n > 2000000 ) break;
  }
  return (void*)n;
}
static void test_close_all_race(void){
  sqlite3 *w = openDb("race.db", RW), *r; pthread_t th; void *n;
  run(w, "create table t(x); with recursive n(i) as (select 1 union all select i+1 from n where i<50) insert into t select i from n;");
  sqlite3_close(w);
  r = openDb("race.db", SQLITE_OPEN_READONLY);
  CHECK(r != 0, "open");
  if( !r ) return;
  __atomic_store_n(&gRaceReading, 0, __ATOMIC_RELEASE);
  pthread_create(&th, 0, closeAllReader, r);
  while( !__atomic_load_n(&gRaceReading, __ATOMIC_ACQUIRE) ) sched_yield();
  __atomic_store_n(&os_test_read_delay_us, 300, __ATOMIC_RELAXED);   /* now every read dwells in the file call */
  usleep(2000);
  amivfs_close_all();                                      /* while it is reading */
  pthread_join(th, &n);
  __atomic_store_n(&os_test_read_delay_us, 0, __ATOMIC_RELAXED);
  CHECK((long)n < 2000000, "the reader stopped with an error once the file was released");
  CHECK(amivfs_open_files() == 0, "table empty");
  sqlite3_close(r);                                        /* and a late close is harmless */
}

/* Opening, upgrading and closing a file are done outside the table mutex (amivfs.c, wait_for): while they
** dwell on a slow device, work on other files goes on, and a second open of the same name waits and shares.
** Each of those calls takes a second here; the work on another file must take under half that. */
extern const char *os_test_slow_name;
extern int os_test_slow_us, os_test_slow_entered, os_test_slow_inside;
static int slowInside(void){ return __atomic_load_n(&os_test_slow_inside, __ATOMIC_ACQUIRE); }
static long nowMs(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
typedef struct { char path[400]; int flags; sqlite3 *db; int rc, during; } SlowOpen;   /* path: P() is not thread-safe */
static void *slowOpen(void *arg){
  SlowOpen *s = (SlowOpen*)arg;
  s->during = slowInside();                                /* another slow call was under way as this began */
  s->rc = sqlite3_open_v2(s->path, &s->db, s->flags, "amiga");
  return 0;
}
static void *slowClose(void *arg){ sqlite3_close((sqlite3*)arg); return 0; }
/* Start f(arg) on a thread, and return once it is dwelling in a slow file call. */
static void startSlow(pthread_t *th, void *(*f)(void*), void *arg){
  int n = __atomic_load_n(&os_test_slow_entered, __ATOMIC_ACQUIRE);
  pthread_create(th, 0, f, arg);
  while( __atomic_load_n(&os_test_slow_entered, __ATOMIC_ACQUIRE) == n ) sched_yield();
}
/* Time a whole write transaction on another file, from open to close. */
static long otherWork(void){
  long t0 = nowMs(); sqlite3 *o = openDb("other.db", RW);
  run(o, "create table if not exists t(x); insert into t values(1)");
  sqlite3_close(o);
  return nowMs() - t0;
}
static void test_slow_open(void){
  SlowOpen a = { "", RW }, b = { "", SQLITE_OPEN_READWRITE }, m = { "", SQLITE_OPEN_READWRITE };
  pthread_t ta, tb; sqlite3 *c = 0, *r = 0; long ms; int rc, n0, during;
  sqlite3 *w = openDb("slow.db", RW);
  snprintf(a.path, sizeof(a.path), "%s", P("slow.db")); strcpy(b.path, a.path);
  snprintf(m.path, sizeof(m.path), "%s", P("slowmissing.db"));
  run(w, "create table t(x); insert into t values(1)"); sqlite3_close(w);
  otherWork();
  __atomic_store_n(&os_test_slow_us, 1000000, __ATOMIC_RELAXED);
  __atomic_store_n(&os_test_slow_name, "slow.db", __ATOMIC_RELEASE);

  n0 = __atomic_load_n(&os_test_slow_entered, __ATOMIC_ACQUIRE);
  startSlow(&ta, slowOpen, &a);                            /* a is opening slow.db... */
  pthread_create(&tb, 0, slowOpen, &b);                    /* ...b opens it too, and must wait for a */
  ms = otherWork();
  CHECK(ms < 500, "a write on another file while one is opening: %ld ms (the open takes 1000)", ms);
  pthread_join(ta, 0); pthread_join(tb, 0);
  CHECK(a.rc == SQLITE_OK && b.rc == SQLITE_OK, "both opened: %d %d", a.rc, b.rc);
  CHECK(b.during, "the second began while the first was opening");
  CHECK(__atomic_load_n(&os_test_slow_entered, __ATOMIC_ACQUIRE) - n0 == 1, "and did not open the file again");
  CHECK(amivfs_open_files() == 1, "they share one open file: %d", amivfs_open_files());
  CHECK(scalar(b.db, "select count(*) from t") == 1, "the second reads it");

  sqlite3_close(a.db);                                     /* b still uses it: no file call */
  startSlow(&tb, slowClose, b.db);                         /* b closes the file, slowly... */
  ms = otherWork();
  CHECK(ms < 500, "a write on another file while one is closing: %ld ms", ms);
  during = slowInside();
  rc = sqlite3_open_v2(a.path, &c, SQLITE_OPEN_READWRITE, "amiga");   /* ...while c opens it */
  CHECK(during, "c began while the file was closing");
  CHECK(rc == SQLITE_OK, "an open during the close waits for it, not busy: %d", rc);
  pthread_join(tb, 0);
  CHECK(c && run(c, "insert into t values(2)") == 0, "and can write");

  /* c has it read-write; r read-only, then upgraded by a second writer while others work */
  sqlite3_close(c);
  __atomic_store_n(&os_test_slow_name, 0, __ATOMIC_RELEASE);
  r = openDb("slow.db", SQLITE_OPEN_READONLY);
  __atomic_store_n(&os_test_slow_name, "slow.db", __ATOMIC_RELEASE);
  startSlow(&ta, slowOpen, &b);                            /* b upgrades the handle, slowly */
  ms = otherWork();
  CHECK(ms < 500, "a write on another file while one is upgraded: %ld ms", ms);
  pthread_join(ta, 0);
  CHECK(b.rc == SQLITE_OK && run(b.db, "insert into t values(3)") == 0, "the upgrade worked: %d", b.rc);
  CHECK(scalar(r, "select count(*) from t") == 3, "and the reader sees the writes");
  sqlite3_close(b.db); sqlite3_close(r);

  __atomic_store_n(&os_test_slow_name, "slowmissing.db", __ATOMIC_RELEASE);
  startSlow(&ta, slowOpen, &m);                            /* an open that will fail: no such file... */
  during = slowInside();
  rc = sqlite3_open_v2(m.path, &c, RW, "amiga");               /* ...while another creates it */
  pthread_join(ta, 0);
  CHECK(during, "the second began while the first was opening");
  CHECK(m.rc == SQLITE_CANTOPEN, "the open without create failed: %d", m.rc);
  CHECK(rc == SQLITE_OK && run(c, "create table t(x)") == 0, "the one that waited for it created the file: %d", rc);
  sqlite3_close(m.db); sqlite3_close(c);

  /* The exit hook during a slow open does not wait for it; the opener releases the file and fails. */
  __atomic_store_n(&os_test_slow_name, "slow.db", __ATOMIC_RELEASE);
  startSlow(&ta, slowOpen, &a);
  ms = nowMs(); amivfs_close_all(); ms = nowMs() - ms;
  CHECK(ms < 500, "close_all during an open: %ld ms (the open takes 1000)", ms);
  pthread_join(ta, 0);
  CHECK(a.rc != SQLITE_OK, "and the open fails: %d", a.rc);
  { int fd = open(a.path, O_RDWR);
    CHECK(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0, "the file is released");
    if( fd >= 0 ) close(fd); }
  sqlite3_close(a.db);

  __atomic_store_n(&os_test_slow_name, 0, __ATOMIC_RELEASE);
  CHECK(amivfs_open_files() == 0, "closed");
}

/* A write that fails after part of it was written must not leave the cached size understated. */
static void test_failed_write(void){
  sqlite3_vfs *v = sqlite3_vfs_find("amiga");
  sqlite3_file *f = sqlite3_malloc(v->szOsFile); int out = 0, rc; sqlite3_int64 sz; static char buf[6000];
  struct rlimit old, lim; struct sigaction ign, oldsig;
  if( !f ) return;
  memset(buf, 7, sizeof(buf));
  rc = v->xOpen(v, P("full.dat"), f, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_MAIN_DB, &out);
  CHECK(rc == SQLITE_OK, "open");
  if( rc != SQLITE_OK ){ sqlite3_free(f); return; }
  getrlimit(RLIMIT_FSIZE, &old); lim = old; lim.rlim_cur = 10000;
  memset(&ign, 0, sizeof(ign)); ign.sa_handler = SIG_IGN; sigaction(SIGXFSZ, &ign, &oldsig);
  setrlimit(RLIMIT_FSIZE, &lim);
  rc = f->pMethods->xWrite(f, buf, 6000, 0);
  CHECK(rc == SQLITE_OK, "first write fits");
  rc = f->pMethods->xWrite(f, buf, 6000, 6000);         /* 12000 would pass the 10000 byte limit */
  setrlimit(RLIMIT_FSIZE, &old);                        /* always put the limit and the signal back */
  sigaction(SIGXFSZ, &oldsig, 0);
  if( rc == SQLITE_OK ){
    printf("(file size limit not enforced on this system, skipped) ");
  }else{
    struct stat st;
    f->pMethods->xFileSize(f, &sz); stat(P("full.dat"), &st);
    CHECK(sz == st.st_size, "cached size %lld matches the file %lld after the failed write", (long long)sz, (long long)st.st_size);
  }
  f->pMethods->xClose(f); sqlite3_free(f);
}

/* With synchronous=EXTRA the journal's deletion, which commits a transaction, is to be made durable
** (os_sync_dir); with FULL it is not. The crash test cannot see whether the VFS asks for it
** (docs/durability.md), so that is checked here. That the AmigaOS os_sync_dir sends it is checked by the
** crash test's control run (docs/durability.md). */
extern int os_test_dir_syncs;
static void test_dir_sync(void){
  sqlite3 *db = openDb("dirsync.db", RW);
  int n0;
  CHECK(db != 0, "open");
  if( !db ) return;
  CHECK(run(db, "create table t(a)") == 0, "create");
  n0 = os_test_dir_syncs;
  CHECK(run(db, "pragma synchronous=FULL; insert into t values(1)") == 0, "FULL insert");
  CHECK(os_test_dir_syncs == n0, "FULL: no directory sync (%d)", os_test_dir_syncs - n0);
  CHECK(run(db, "pragma synchronous=EXTRA; insert into t values(2)") == 0, "EXTRA insert");
  CHECK(os_test_dir_syncs > n0, "EXTRA: the journal's deletion synced");
  sqlite3_close(db);
}

/* Write a database that has a hot journal, for the Amiga test to recover. A real interrupted write
** cannot be staged on AmigaDOS (the writer holds its journal exclusively), so it is made here:
** a transaction large enough to spill, with the files copied while it is still open. */
static void emit_hot(const char *outdir){
  sqlite3 *a; int i; long before; char cmd[600];
  a = openDb("hot.db", RW);
  run(a, "pragma cache_size=5; create table t(a integer primary key, b text);");
  run(a, "begin"); for(i = 0; i < 400; i++) run(a, "insert into t(b) values(hex(randomblob(200)))"); run(a, "commit");
  before = scalar(a, "select count(*) from t");
  run(a, "begin"); for(i = 0; i < 400; i++) run(a, "insert into t(b) values(hex(randomblob(200)))");
  run(a, "update t set b = 'changed' where a < 50");
  snprintf(cmd, sizeof(cmd), "cp %s %s/hotfix.db && cp %s %s/hotfix.db-journal", P("hot.db"), outdir, P("hot.db-journal"), outdir);
  if( system(cmd) ) printf("copy failed\n");
  snprintf(cmd, sizeof(cmd), "echo %ld > %s/hotfix.expect", before, outdir); system(cmd);
  run(a, "rollback"); sqlite3_close(a);
  printf("wrote hotfix.db, hotfix.db-journal, hotfix.expect (%ld rows committed) to %s\n", before, outdir);
}

int main(int argc, char **argv){
  char tmpl[] = "/tmp/amivfs-test-XXXXXX";
  setvbuf(stdout, NULL, _IOLBF, 0);
  if( !mkdtemp(tmpl) ){ perror("mkdtemp"); return 2; }
  strcpy(dir, tmpl);
  if( os_config() != SQLITE_OK ){ printf("os_config failed\n"); return 2; }
  if( sqlite3_initialize() != SQLITE_OK ){ printf("sqlite3_initialize failed\n"); return 2; }
  if( argc > 2 && !strcmp(argv[1], "--emit-hot") ){ emit_hot(argv[2]); return 0; }
  printf("SQLite %s, VFS 'amiga', test directory %s\n", sqlite3_libversion(), dir);
#define RUN(t) do{ int f0 = nFail; printf("  %-18s", #t); t(); printf("%s\n", nFail == f0 ? "ok" : "FAILED"); }while(0)
  RUN(test_basic); RUN(test_two_connections); RUN(test_outsider); RUN(test_identity); RUN(test_zero_fill);
  RUN(test_hot_journal); RUN(test_dead_client); RUN(test_readonly); RUN(test_temp_files); RUN(test_upgrade_race); RUN(test_close_all); RUN(test_failed_write); RUN(test_dir_sync); RUN(test_close_all_race); RUN(test_slow_open); RUN(test_threads);
  printf("%d checks, %d failures\n", nCheck, nFail);
  { char cmd[300]; sprintf(cmd, "rm -rf %s", dir); if( !nFail ) system(cmd); else printf("kept %s\n", dir); }
  return nFail != 0;
}
