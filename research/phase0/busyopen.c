/* Phase 0: what does SQLite do when a VFS's xOpen for the main database returns SQLITE_BUSY?
** Wraps the default VFS; opens of a name containing "busy" fail with the code in g_rc. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "sqlite3.h"

static sqlite3_vfs *under;
static int g_rc = SQLITE_BUSY, g_opens = 0, g_busyCalls = 0;

static int vOpen(sqlite3_vfs *v, sqlite3_filename n, sqlite3_file *f, int fl, int *o){
  if( n && strstr(n, "busy") && (fl & SQLITE_OPEN_MAIN_DB) ){ g_opens++; f->pMethods = 0; return g_rc; }
  return under->xOpen(under, n, f, fl, o);
}
static sqlite3_vfs wrap;
static int busyHandler(void *p, int n){ g_busyCalls++; return n < 3; }

static void attempt(const char *label, int flags, int useHandler){
  sqlite3 *db = 0; char *err = 0; int rc, rc2 = -1;
  g_opens = g_busyCalls = 0;
  rc = sqlite3_open_v2("busy.db", &db, flags, "busywrap");
  printf("%-34s open_v2 rc=%d (%s) db=%s errcode=%d xOpen calls=%d", label, rc, sqlite3_errstr(rc),
         db ? "non-null" : "NULL", db ? sqlite3_errcode(db) : -1, g_opens);
  if( db ){
    if( useHandler ) sqlite3_busy_timeout(db, 200);
    rc2 = sqlite3_exec(db, "select 1;", 0, 0, &err);
    printf("; first exec rc=%d (%s) busy handler calls=%d", rc2, err ? err : "ok", g_busyCalls);
    sqlite3_free(err); sqlite3_close(db);
  }
  printf("\n");
}

int main(void){
  sqlite3_initialize();
  under = sqlite3_vfs_find(0); wrap = *under; wrap.zName = "busywrap"; wrap.xOpen = vOpen;
  wrap.szOsFile = under->szOsFile; wrap.pNext = 0; sqlite3_vfs_register(&wrap, 0);
  printf("SQLite %s\n", sqlite3_libversion());
  g_rc = SQLITE_BUSY;
  attempt("xOpen returns SQLITE_BUSY", SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE, 1);
  attempt("  read-only", SQLITE_OPEN_READONLY, 1);
  g_rc = SQLITE_CANTOPEN;
  attempt("xOpen returns SQLITE_CANTOPEN", SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE, 1);
  g_rc = SQLITE_LOCKED;
  attempt("xOpen returns SQLITE_LOCKED", SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE, 1);
  g_rc = SQLITE_IOERR_LOCK;
  attempt("xOpen returns SQLITE_IOERR_LOCK", SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE, 1);
  return 0;
}
