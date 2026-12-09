/* Phase 0 smoke test: unmodified amalgamation, SQLITE_OS_OTHER, stub VFS, in-memory database. */
#include <stdio.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <exec/tasks.h>
#include "sqlite3.h"

static int vOpen(sqlite3_vfs *v, sqlite3_filename n, sqlite3_file *f, int fl, int *o){ f->pMethods = 0; return SQLITE_CANTOPEN; }
static int vDelete(sqlite3_vfs *v, const char *n, int s){ return SQLITE_IOERR_DELETE; }
static int vAccess(sqlite3_vfs *v, const char *n, int fl, int *r){ *r = 0; return SQLITE_OK; }
static int vFull(sqlite3_vfs *v, const char *n, int nOut, char *z){ sqlite3_snprintf(nOut, z, "%s", n); return SQLITE_OK; }
static int vRand(sqlite3_vfs *v, int n, char *z){ memset(z, 0x5a, n); return n; }
static int vSleep(sqlite3_vfs *v, int us){ return us; }
static int vTime(sqlite3_vfs *v, double *p){ *p = 2461384.5; return SQLITE_OK; }
static sqlite3_vfs stubVfs = { 1, sizeof(sqlite3_file), 256, 0, "stub", 0,
  vOpen, vDelete, vAccess, vFull, 0, 0, 0, 0, vRand, vSleep, vTime, 0 };
int sqlite3_os_init(void){ return sqlite3_vfs_register(&stubVfs, 1); }
int sqlite3_os_end(void){ return SQLITE_OK; }

static int cb(void *p, int n, char **v, char **c){
  int i; for(i=0;i<n;i++) printf("%s%s", i?"|":"", v[i]?v[i]:"NULL"); printf("\n"); return 0; }

static const char *sql[] = {
  "select sqlite_version(), sqlite_source_id();",
  "create table t(a integer primary key, b text, c real);",
  "with recursive n(i) as (select 1 union all select i+1 from n where i<2000) insert into t select i, 'row'||i, i*1.5 from n;",
  "create index tb on t(b);",
  "select count(*), sum(a), avg(c), max(b) from t;",
  "select 9223372036854775807, -9223372036854775807-1, 4294967296*3, 1e300*10, 0.1+0.2, 1.0/3, round(2.5), 123456789012345678;",
  "select a,b,c from t where b like 'row19_7' order by c desc limit 3;",
  "select json_extract('{\"a\":[1,2,{\"b\":3.25}]}', '$.a[2].b'), json_array(1,'x',null);",
  "select date('2026-12-09','+30 days'), strftime('%s','2038-01-19 03:14:08'), julianday('2000-01-01');",
  "select x.a, y.a from t x join t y on y.a = x.a*2 where x.a between 10 and 12;",
  "select printf('%.15g %d %lld %s %08.3f', 3.141592653589793, 42, 1099511627776, 'str', 2.5);",
  "select group_concat(a) over (order by a rows between 1 preceding and 1 following) from t where a<5;",
  "pragma integrity_check;",
  "select ((((((((((1+2)*3)-4)*5)+6)*7)-8)*9)+10)*11) + (select count(*) from (select * from t where a in (select a from t where c > 100 group by b having count(*)=1)));",
  0 };

int main(void){
  struct Task *me = FindTask(0);
  struct Process *pr = (struct Process *)me;
  struct CommandLineInterface *cli = (struct CommandLineInterface *)BADDR(pr->pr_CLI);
  unsigned char *lo, *hi, *sp = (unsigned char *)&me, *p;
  sqlite3 *db; char *err = 0; int rc, i;
  sqlite3_int64 used, hw;
  /* stack bounds: CLI processes run on a stack described by pr_ReturnAddr, not tc_SPLower */
  if( cli ){ hi = (unsigned char *)pr->pr_ReturnAddr + 4; lo = hi - *(ULONG *)pr->pr_ReturnAddr; }
  else { lo = me->tc_SPLower; hi = me->tc_SPUpper; }
  for(p = lo + 16; p < sp - 256; p++) *p = 0xA5;
  rc = sqlite3_open(":memory:", &db);
  printf("open rc=%d\n", rc);
  if( rc ) return 20;
  for(i=0; sql[i]; i++){
    rc = sqlite3_exec(db, sql[i], cb, 0, &err);
    if( rc ){ printf("ERR %d: %s\n  in: %s\n", rc, err, sql[i]); sqlite3_free(err); err = 0; }
  }
  sqlite3_status64(SQLITE_STATUS_MEMORY_USED, &used, &hw, 0);
  printf("memory used=%ld highwater=%ld\n", (long)used, (long)hw);
  sqlite3_close(db);
  for(p = lo + 16; p < sp && *p == 0xA5; p++);
  printf("stack size=%ld deepest use=%ld bytes below main\n", (long)(hi-lo), (long)(sp - p));
  return 0;
}
