/* Phase 0 stack probe: run generated SQL of increasing depth against :memory: and report the
** deepest stack use of each statement, found by filling the free stack with a pattern first. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <exec/tasks.h>
#include "sqlite3.h"

static unsigned char *lo, *hi;
static sqlite3 *db;

static int cb(void *p, int n, char **v, char **c){ ++*(int *)p; return 0; }

/* Run one statement; return bytes of stack used below this frame, or -1 on SQL error. */
static long probe(const char *label, int depth, const char *sql){
  unsigned char *sp = (unsigned char *)&sp, *p;
  char *err = 0; int rows = 0, rc; long used;
  for(p = lo + 16; p < sp - 128; p++) *p = 0xA5;
  rc = sqlite3_exec(db, sql, cb, &rows, &err);
  for(p = lo + 16; p < sp && *p == 0xA5; p++);
  used = (long)(sp - p);
  if( depth ) printf("%-24s %5d %8ld  %s%s\n", label, depth, used, rc ? "ERR " : "ok", rc ? err : "");
  else        printf("%-24s       %8ld  %s%s\n", label, used, rc ? "ERR " : "ok", rc ? err : "");
  sqlite3_free(err);
  return rc ? -1 : used;
}

static char *buf; static size_t bufN;
static void add(const char *z){ size_t n = strlen(z), u = strlen(buf);
  if( u + n + 1 > bufN ){ bufN = (u + n + 1) * 2; buf = realloc(buf, bufN); } memcpy(buf + u, z, n + 1); }
static void rep(const char *z, int n){ while( n-- > 0 ) add(z); }

int main(int argc, char **argv){
  struct Process *pr = (struct Process *)FindTask(0);
  static const int depths[] = { 1, 10, 50, 100, 200, 500, 1000, 0 };
  char tmp[160]; int i, d;
  /* a CLI process runs on a stack described by pr_ReturnAddr, not tc_SPLower */
  if( pr->pr_CLI ){ hi = (unsigned char *)pr->pr_ReturnAddr + 4; lo = hi - *(ULONG *)pr->pr_ReturnAddr; }
  else { lo = pr->pr_Task.tc_SPLower; hi = pr->pr_Task.tc_SPUpper; }
  buf = malloc(bufN = 65536); buf[0] = 0;
  if( sqlite3_open(":memory:", &db) ) return 20;
  if( argc > 1 ) sqlite3_limit(db, SQLITE_LIMIT_EXPR_DEPTH, atoi(argv[1]));
  printf("stack %ld bytes, %ld free at main; expr depth limit %d\n", (long)(hi - lo),
         (long)((unsigned char *)&pr - lo), sqlite3_limit(db, SQLITE_LIMIT_EXPR_DEPTH, -1));
  printf("%-24s %5s %8s\n", "workload", "depth", "stack");

  probe("create table", 0, "create table t(a integer primary key, b text, c real, d int);");
  probe("insert 5000 rows (cte)", 0, "with recursive n(i) as (select 1 union all select i+1 from n where i<5000)"
        " insert into t select i, 'row'||(i*7919%5000), i*1.5, i%97 from n;");
  probe("create index", 0, "create index tb on t(b); create index td on t(d,c);");
  probe("analyze", 0, "analyze;");
  probe("aggregate + group by", 0, "select d, count(*), sum(c), group_concat(b) from t group by d having count(*)>3 order by 2 desc;");
  probe("sort 5000 (no index)", 0, "select * from t order by c*-1, b;");
  probe("window functions", 0, "select a, sum(c) over (partition by d order by a rows between 3 preceding and 3 following), rank() over (order by b) from t;");
  probe("correlated subquery", 0, "select a,(select count(*) from t y where y.d=x.d and y.a<x.a) from t x where a<300;");
  probe("update + delete", 0, "update t set c=c+1 where d in (select d from t where a%13=0); delete from t where a%11=0;");
  probe("like/glob", 0, "select count(*) from t where b like '%1%2%3%' or b glob '*[0-9]9*[0-9]';");
  probe("json", 0, "select json_group_array(json_object('a',a,'b',b)) from t where a<500;"
        "select count(*) from json_tree((select json_group_array(json_object('a',a,'b',json_array(b,c))) from t where a<300));");
  probe("date/printf", 0, "select strftime('%Y-%m-%d %H:%M:%f', a*86400.5, 'unixepoch', '+1 month'), printf('%.15g %,d %s', c, a, b) from t;");
  probe("vacuum", 0, "vacuum;");
  probe("integrity_check", 0, "pragma integrity_check;");
  probe("create view + trigger", 0, "create view v as select a,b,d from t where c>10;"
        "create table log(x); create trigger tr after update on t begin insert into log values(new.a); end;"
        "update t set d=d+1 where a<50; select count(*) from v join log on x=a;");
  probe("alter table", 0, "alter table t add column e default 5; alter table t rename column e to f; alter table t drop column f;");

  for(i = 0; (d = depths[i]) != 0; i++){       /* nested arithmetic expression */
    buf[0] = 0; add("select "); rep("(", d); add("1"); rep("+1)", d); add(";");
    if( probe("nested (..+1)", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* left-deep chain, not parenthesised */
    buf[0] = 0; add("select 1"); rep("+a", d); add(" from t where a<3;");
    if( probe("chain 1+a+a+..", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* AND/OR chain in WHERE */
    buf[0] = 0; add("select count(*) from t where a=1"); rep(" or (a>2 and d<5)", d); add(";");
    if( probe("where or/and chain", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* nested function calls */
    buf[0] = 0; add("select "); rep("abs(", d); add("-1"); rep(")", d); add(";");
    if( probe("nested abs(..)", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* nested scalar subqueries */
    buf[0] = 0; add("select "); rep("(select ", d); add("1"); rep(")", d); add(";");
    if( probe("nested (select ..)", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* nested FROM subqueries */
    buf[0] = 0; add("select * from "); rep("(select * from ", d); add("(select 1)"); rep(")", d); add(";");
    if( probe("nested from (select)", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* compound select */
    buf[0] = 0; add("select 1"); rep(" union all select 1", d); add(";");
    if( probe("union all chain", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* compound select needing a sort */
    buf[0] = 0; add("select 1"); rep(" union select 2", d); add(" order by 1;");
    if( probe("union chain + order by", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0 && d <= 50; i++){  /* join width (limit is 64 tables) */
    int k; buf[0] = 0; add("select count(*) from t t0");
    for(k = 1; k <= d; k++){ sprintf(tmp, " join t t%d on t%d.a=t%d.a", k, k, k-1); add(tmp); }
    add(" where t0.a<20;");
    if( probe("join width", d, buf) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* views stacked on views */
    int k; buf[0] = 0; add("create temp view w0 as select a,d from t where a<10;");
    for(k = 1; k <= d; k++){ sprintf(tmp, "create temp view w%d as select a,d+1 as d from w%d;", k, k-1); add(tmp); }
    sprintf(tmp, "select count(*) from w%d;", d); add(tmp);
    for(k = d; k >= 0; k--){ sprintf(tmp, "drop view w%d;", k); add(tmp); }
    if( probe("stacked views", d, buf) < 0 ) break; }
  probe("recursive trigger setup", 0, "pragma recursive_triggers=on; create table r(n);"
        "create trigger rt after insert on r when new.n>0 begin insert into r values(new.n-1); end;");
  for(i = 0; (d = depths[i]) != 0; i++){
    sprintf(tmp, "insert into r values(%d); delete from r;", d - 1);
    if( probe("recursive trigger", d, tmp) < 0 ) break; }
  for(i = 0; (d = depths[i]) != 0; i++){       /* nested JSON */
    buf[0] = 0; add("select json_extract('"); rep("[", d); add("1"); rep("]", d); add("','$'), json_valid('");
    rep("{\"a\":", d); add("1"); rep("}", d); add("');");
    if( probe("nested json", d, buf) < 0 ) break; }
  sqlite3_close(db);
  return 0;
}
