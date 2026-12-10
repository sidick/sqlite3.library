/* The library entries that are not a plain call to the SQLite function of the
** same name. See OVERRIDE and VARARGS in tools/genif.py. */
#include "amilib.h"

/* sqlite3_db_config() takes arguments that depend on the option, so each option
** that is allowed is read by name. An option not listed here is refused: guessing
** its arguments would read whatever follows on the stack. MAINDBNAME is refused too
** (SQLite keeps the pointer, into a client that may exit), and LOOKASIDE is allowed
** only with no buffer of the client's. */
int amilib_sqlite3_db_vconfig(sqlite3 *db, int op, va_list ap)
{
  switch( op ){
    case SQLITE_DBCONFIG_LOOKASIDE: {
      void *p = va_arg(ap, void *);
      int sz = va_arg(ap, int);
      int n = va_arg(ap, int);
      if( p ) return SQLITE_MISUSE;
      return sqlite3_db_config(db, op, p, sz, n);
    }
    case SQLITE_DBCONFIG_ENABLE_FKEY:
    case SQLITE_DBCONFIG_ENABLE_TRIGGER:
    case SQLITE_DBCONFIG_ENABLE_FTS3_TOKENIZER:
    case SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION:
    case SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE:
    case SQLITE_DBCONFIG_ENABLE_QPSG:
    case SQLITE_DBCONFIG_TRIGGER_EQP:
    case SQLITE_DBCONFIG_RESET_DATABASE:
    case SQLITE_DBCONFIG_DEFENSIVE:
    case SQLITE_DBCONFIG_WRITABLE_SCHEMA:
    case SQLITE_DBCONFIG_LEGACY_ALTER_TABLE:
    case SQLITE_DBCONFIG_DQS_DML:
    case SQLITE_DBCONFIG_DQS_DDL:
    case SQLITE_DBCONFIG_ENABLE_VIEW:
    case SQLITE_DBCONFIG_LEGACY_FILE_FORMAT:
    case SQLITE_DBCONFIG_TRUSTED_SCHEMA:
    case SQLITE_DBCONFIG_STMT_SCANSTATUS:
    case SQLITE_DBCONFIG_REVERSE_SCANORDER:
    case SQLITE_DBCONFIG_ENABLE_ATTACH_CREATE:
    case SQLITE_DBCONFIG_ENABLE_ATTACH_WRITE:
    case SQLITE_DBCONFIG_FP_DIGITS:           /* a no-op since 3.55.0, still (int, int *) */
    case SQLITE_DBCONFIG_VDBE_TRACE:
    case SQLITE_DBCONFIG_ENABLE_COMMENTS: {   /* an int and an int * for the result */
      int v = va_arg(ap, int);
      int *pRes = va_arg(ap, int *);
      return sqlite3_db_config(db, op, v, pRes);
    }
    case SQLITE_DBCONFIG_MAINDBNAME:          /* refused on purpose, see above */
    default:
      return SQLITE_MISUSE;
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
int amilib_vconfig(void *base, int op, va_list ap)
{
  (void)base; (void)op; (void)ap;
  return SQLITE_MISUSE;
}

/* SQLite's lifetime belongs to the library, not to any one client. */
int amilib_shutdown(void *base)
{
  (void)base;
  return SQLITE_OK;
}
