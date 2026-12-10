/* One client program for the library boundary. It uses only the standard
** SQLite API, and prints a transcript of what it saw.
**
** Built twice on the host and the transcripts compared:
**   - against upstream's sqlite3.h and the amalgamation (the reference);
**   - against the generated client header, whose calls go through the library
**     entries with 64-bit values and doubles split into halves (the boundary).
** On the Amiga the same source is built against the real library. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include "sqlite3.h"

/* All output goes through SQLite's formatter: it handles %lld and %g itself, and the client then needs
** nothing from its C library's floating point (which on the Amiga is the system math library). */
static void pr(const char *fmt, ...)
{
  va_list ap;
  char *z;
  va_start(ap, fmt);
  z = sqlite3_vmprintf(fmt, ap);
  va_end(ap);
  fputs(z ? z : "(out of memory)", stdout);
  sqlite3_free(z);
}

static int fails;
#define CHECK(c) do{ if(!(c)){ pr("FAIL line %d: %s\n", __LINE__, #c); fails++; } }while(0)

static void show64(const char *what, sqlite3_int64 v)
{
  pr("%s = %lld (0x%llx)\n", what, (long long)v, (unsigned long long)v);
}
/* Doubles are shown through SQLite's own formatter (the client's C library may not format them) and
** as their exact bits, so one wrong bit in the last place shows. */
static void showd(const char *what, double v)
{
  unsigned long long u;
  memcpy(&u, &v, 8);
  pr("%s = %.17g [%08x%08x]\n", what, v, (unsigned)(u >> 32), (unsigned)(u & 0xffffffffUL));
}

static int row_cb(void *p, int n, char **v, char **names)
{
  int i;
  (void)p;
  for(i=0;i<n;i++) pr("%s%s=%s", i?",":"row ", names[i], v[i]?v[i]:"NULL");
  pr("\n");
  return 0;
}

/* SQL functions that take and return 64-bit and double values */
static void fn_scale(sqlite3_context *c, int n, sqlite3_value **a)
{
  double d = sqlite3_value_double(a[0]);
  sqlite3_result_double(c, d * 2.5);
}
static void fn_big(sqlite3_context *c, int n, sqlite3_value **a)
{
  sqlite3_int64 v = sqlite3_value_int64(a[0]);
  sqlite3_result_int64(c, v + 0x100000001LL);
}
static void fn_text64(sqlite3_context *c, int n, sqlite3_value **a)
{
  sqlite3_result_text64(c, "text from a function", 20, SQLITE_TRANSIENT, SQLITE_UTF8);
}
static int coll_rev(void *p, int la, const void *a, int lb, const void *b)
{
  return -memcmp(a, b, la < lb ? la : lb);
}
static void destroy(void *p){ pr("destroyed %s\n", (const char*)p); }

static void test_values(sqlite3 *db)
{
  sqlite3_stmt *st;
  static const sqlite3_int64 i64s[] = { 0, 1, -1, 0x7fffffffLL, 0x80000000LL, -0x80000000LL,
    0xffffffffLL, 0x100000000LL, 0x123456789abcdef0LL, 0x7fffffffffffffffLL, (-0x7fffffffffffffffLL-1) };
  /* Doubles as exact bit patterns: a compiler's own conversion of a literal like 1e300 can differ in the last
  ** place (vbcc's does), and the point here is what crosses the boundary, not how a compiler parses text. */
  static const unsigned long hi[] = { 0x00000000UL, 0x80000000UL, 0x3FF00000UL, 0xBFF80000UL, 0x400921FBUL,
    0x7E37E43CUL, 0x81A56E1FUL, 0x00000000UL, 0x7FEFFFFFUL, 0x419D6F34UL };
  static const unsigned long lo[] = { 0x00000000UL, 0x00000000UL, 0x00000000UL, 0x00000000UL, 0x54442D18UL,
    0x8800759CUL, 0xC2F8F359UL, 0x00000001UL, 0xFFFFFFFFUL, 0x57F35BA8UL };
  double dbls[sizeof(hi)/sizeof(hi[0])];
  unsigned i;
  for(i=0;i<sizeof(hi)/sizeof(hi[0]);i++){ unsigned long long b = ((unsigned long long)hi[i] << 32) | lo[i]; memcpy(&dbls[i], &b, 8); }
  CHECK(sqlite3_prepare_v2(db, "INSERT INTO t(i,d) VALUES(?1,?2)", -1, &st, 0)==SQLITE_OK);
  for(i=0;i<sizeof(i64s)/sizeof(i64s[0]);i++){
    sqlite3_reset(st);
    sqlite3_bind_int64(st, 1, i64s[i]);
    sqlite3_bind_double(st, 2, dbls[i % (sizeof(dbls)/sizeof(dbls[0]))]);
    CHECK(sqlite3_step(st)==SQLITE_DONE);
    CHECK(sqlite3_last_insert_rowid(sqlite3_db_handle(st)) == (sqlite3_int64)(i+1));
  }
  sqlite3_finalize(st);
  CHECK(sqlite3_prepare_v2(db, "SELECT rowid, i, d, i*2, d*2 FROM t ORDER BY rowid", -1, &st, 0)==SQLITE_OK);
  while(sqlite3_step(st)==SQLITE_ROW){
    show64("rowid", sqlite3_column_int64(st, 0));
    show64("  i", sqlite3_column_int64(st, 1));
    showd("  d", sqlite3_column_double(st, 2));
    showd("  d2", sqlite3_column_double(st, 4));
  }
  sqlite3_finalize(st);
}

static void test_functions(sqlite3 *db)
{
  sqlite3_stmt *st;
  CHECK(sqlite3_create_function(db, "scale", 1, SQLITE_UTF8, 0, fn_scale, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_create_function_v2(db, "big", 1, SQLITE_UTF8, (void*)"bigapp", fn_big, 0, 0, destroy)==SQLITE_OK);
  CHECK(sqlite3_create_function(db, "t64", 0, SQLITE_UTF8, 0, fn_text64, 0, 0)==SQLITE_OK);
  CHECK(sqlite3_create_collation(db, "rev", SQLITE_UTF8, 0, coll_rev)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(db, "SELECT scale(2.5), scale(-0.1), big(7), big(0x7ffffffe00000000), t64()", -1, &st, 0)==SQLITE_OK);
  CHECK(sqlite3_step(st)==SQLITE_ROW);
  showd("scale(2.5)", sqlite3_column_double(st, 0));
  showd("scale(-0.1)", sqlite3_column_double(st, 1));
  show64("big(7)", sqlite3_column_int64(st, 2));
  show64("big(huge)", sqlite3_column_int64(st, 3));
  pr("t64 = %s (%d bytes)\n", sqlite3_column_text(st, 4), sqlite3_column_bytes(st, 4));
  sqlite3_finalize(st);
  sqlite3_exec(db, "SELECT group_concat(x) FROM (SELECT 'a' x UNION SELECT 'c' UNION SELECT 'b' ORDER BY x COLLATE rev)", row_cb, 0, 0);
}

static void test_text_blob(sqlite3 *db)
{
  sqlite3_stmt *st;
  const unsigned char blob[] = { 0, 1, 2, 3, 0xff };
  CHECK(sqlite3_prepare_v2(db, "SELECT ?1, ?2, ?3, length(?4), hex(?5)", -1, &st, 0)==SQLITE_OK);
  sqlite3_bind_text64(st, 1, "hello 64", 8, SQLITE_TRANSIENT, SQLITE_UTF8);
  sqlite3_bind_text(st, 2, "hello", 5, SQLITE_STATIC);
  sqlite3_bind_blob64(st, 3, blob, sizeof blob, SQLITE_TRANSIENT);
  sqlite3_bind_zeroblob64(st, 4, 100000);
  sqlite3_bind_blob(st, 5, blob, sizeof blob, SQLITE_STATIC);
  CHECK(sqlite3_step(st)==SQLITE_ROW);
  pr("text64=%s text=%s blob=%d zb=%lld hex=%s\n", sqlite3_column_text(st, 0), sqlite3_column_text(st, 1),
         sqlite3_column_bytes(st, 2), (long long)sqlite3_column_int64(st, 3), sqlite3_column_text(st, 4));
  sqlite3_finalize(st);
}

static void test_blob_io(sqlite3 *db)
{
  sqlite3_blob *b;
  char buf[8];
  sqlite3_exec(db, "CREATE TABLE bl(x BLOB); INSERT INTO bl VALUES(zeroblob(16)); INSERT INTO bl VALUES(zeroblob(16))", 0, 0, 0);
  CHECK(sqlite3_blob_open(db, "main", "bl", "x", 2, 1, &b)==SQLITE_OK);
  CHECK(sqlite3_blob_write(b, "ABCDEFG", 8, 4)==SQLITE_OK);
  CHECK(sqlite3_blob_reopen(b, 1)==SQLITE_OK);
  CHECK(sqlite3_blob_write(b, "xyz", 4, 0)==SQLITE_OK);
  CHECK(sqlite3_blob_reopen(b, 2)==SQLITE_OK);
  CHECK(sqlite3_blob_read(b, buf, 8, 4)==SQLITE_OK);
  pr("blob read %.7s, bytes %d\n", buf, sqlite3_blob_bytes(b));
  sqlite3_blob_close(b);
}

static void test_misc(sqlite3 *db)
{
  char *z; char buf[64]; void *p; sqlite3_int64 cur = 0, hi = 0; sqlite3_str *s;
  z = sqlite3_mprintf("%d|%s|%lld|%.3f|%q|%05x", 42, "str", 0x123456789LL, 2.5, "it's", 255);
  pr("mprintf: %s\n", z); sqlite3_free(z);
  sqlite3_snprintf(sizeof buf, buf, "%s-%d", "snp", 7); pr("snprintf: %s\n", buf);
  s = sqlite3_str_new(db);
  sqlite3_str_appendf(s, "%d+%d", 1, 2);
  sqlite3_str_appendall(s, "=3");
  z = sqlite3_str_finish(s); pr("str: %s\n", z); sqlite3_free(z);
  p = sqlite3_malloc64(1000); CHECK(p!=0);
  CHECK(sqlite3_msize(p) >= 1000);
  p = sqlite3_realloc64(p, 5000); CHECK(sqlite3_msize(p) >= 5000);
  sqlite3_free(p);
  CHECK(sqlite3_memory_used() >= 0);
  CHECK(sqlite3_status64(SQLITE_STATUS_MEMORY_USED, &cur, &hi, 0)==SQLITE_OK);
  CHECK(sqlite3_hard_heap_limit64(-1) >= 0);
  show64("soft limit", sqlite3_soft_heap_limit64(-1));
  { int on = -1; CHECK(sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_FKEY, 1, &on)==SQLITE_OK); pr("fkey on=%d\n", on); }
  pr("changes64=%lld total=%lld\n", (long long)sqlite3_changes64(db), (long long)sqlite3_total_changes64(db));
  pr("version %s %d threadsafe %d\n", sqlite3_libversion(), sqlite3_libversion_number(), sqlite3_threadsafe());
  CHECK(strcmp(sqlite3_version, SQLITE_VERSION)==0);
  pr("errstr %s\n", sqlite3_errstr(SQLITE_BUSY));
  CHECK(sqlite3_config(SQLITE_CONFIG_SINGLETHREAD)==SQLITE_MISUSE);
  pr("stricmp %d glob %d like %d\n", sqlite3_stricmp("ABC","abd")<0, sqlite3_strglob("a*c","abc"), sqlite3_strlike("a%c","abc",0));
}

static void test_serialize(sqlite3 *db)
{
  sqlite3_int64 sz = 0; unsigned char *data; sqlite3 *db2; sqlite3_stmt *st;
  data = sqlite3_serialize(db, "main", &sz, 0);
  CHECK(data!=0 && sz>0);
  pr("serialized %ld bytes\n", (long)sz);
  CHECK(sqlite3_open(":memory:", &db2)==SQLITE_OK);
  CHECK(sqlite3_deserialize(db2, "main", data, sz, sz, SQLITE_DESERIALIZE_FREEONCLOSE|SQLITE_DESERIALIZE_RESIZEABLE)==SQLITE_OK);
  CHECK(sqlite3_prepare_v2(db2, "SELECT count(*), sum(d) FROM t", -1, &st, 0)==SQLITE_OK);
  CHECK(sqlite3_step(st)==SQLITE_ROW);
  pr("deserialized: %lld rows, sum %.17g\n", (long long)sqlite3_column_int64(st, 0), sqlite3_column_double(st, 1));
  sqlite3_finalize(st);
  sqlite3_close(db2);
}

#if defined(__mc68000__) || defined(__VBCC__)      /* gcc or vbcc for the 68k */
#include <proto/exec.h>
#include "version.h"
struct Library *SQLite3Base;
#define OPEN_LIB() ((SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) != 0)
#define CLOSE_LIB() CloseLibrary(SQLite3Base)
#else
#define OPEN_LIB() 1
#define CLOSE_LIB() ((void)0)
#endif

int main(void)
{
  sqlite3 *db; char *err = 0;
  setvbuf(stdout, 0, _IOLBF, 0);
  if( !OPEN_LIB() ){ printf("cannot open sqlite3.library\n"); return 20; }   /* not pr(): that is in the library */
  CHECK(sqlite3_initialize()==SQLITE_OK);
  CHECK(sqlite3_open(":memory:", &db)==SQLITE_OK);
  CHECK(sqlite3_exec(db, "CREATE TABLE t(i INTEGER, d REAL)", 0, 0, &err)==SQLITE_OK);
  test_values(db);
  test_functions(db);
  test_text_blob(db);
  test_blob_io(db);
  sqlite3_exec(db, "SELECT i, d FROM t WHERE rowid<4", row_cb, 0, 0);
  test_misc(db);
  test_serialize(db);
  CHECK(sqlite3_exec(db, "SELECT nope FROM", 0, 0, &err)==SQLITE_ERROR);
  pr("error: %s\n", err); sqlite3_free(err);
  CHECK(sqlite3_close(db)==SQLITE_OK);
  pr(fails ? "FAILED %d\n" : "done\n", fails);
  CLOSE_LIB();
  return fails != 0;
}
