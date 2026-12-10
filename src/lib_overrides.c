/* The library entries that are not a plain call to the SQLite function of the
** same name. See OVERRIDE and VARARGS in tools/genif.py. */
#include "amilib.h"

/* sqlite3_db_config() takes arguments that depend on the option. */
int amilib_sqlite3_db_vconfig(sqlite3 *db, int op, va_list ap)
{
  switch( op ){
    case SQLITE_DBCONFIG_MAINDBNAME: {
      const char *z = va_arg(ap, const char *);
      return sqlite3_db_config(db, op, z);
    }
    case SQLITE_DBCONFIG_LOOKASIDE: {
      void *p = va_arg(ap, void *);
      int sz = va_arg(ap, int);
      int n = va_arg(ap, int);
      return sqlite3_db_config(db, op, p, sz, n);
    }
    default: {  /* the on/off options: an int and an int * for the new setting */
      int v = va_arg(ap, int);
      int *pRes = va_arg(ap, int *);
      return sqlite3_db_config(db, op, v, pRes);
    }
  }
}

int amilib_sqlite3_vtab_vconfig(sqlite3 *db, int op, va_list ap)
{
  if( op==SQLITE_VTAB_CONSTRAINT_SUPPORT ){
    return sqlite3_vtab_config(db, op, va_arg(ap, int));
  }
  return sqlite3_vtab_config(db, op);
}

void amilib_sqlite3_vlog(int iErrCode, const char *zFormat, va_list ap)
{
  char *z = sqlite3_vmprintf(zFormat, ap);
  sqlite3_log(iErrCode, "%s", z ? z : "");
  sqlite3_free(z);
}

/* Global configuration is the library's own, set once when it starts. SQLite
** already refuses almost all of it after initialisation; the rest (the log
** callback, a pointer into a client that may exit) is refused here. */
int amilib_vconfig(int op, va_list ap)
{
  (void)op; (void)ap;
  return SQLITE_MISUSE;
}

/* SQLite's lifetime belongs to the library, not to any one client. */
int amilib_shutdown(void)
{
  return SQLITE_OK;
}
