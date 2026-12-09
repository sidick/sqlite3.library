/*
** lockmgr: SQLite's database lock states, shared by every connection inside the library.
**
** This is pure bookkeeping with no operating system calls. The caller serialises all calls
** on one LmDb with a single mutex. Design and rationale: docs/locking.md.
**
** The states and the rules for moving between them are the ones SQLite's own Unix VFS
** implements with byte-range locks, so SQLite behaves here exactly as it does there.
*/
#ifndef LOCKMGR_H
#define LOCKMGR_H

/* Same values as SQLITE_LOCK_*, so the VFS can pass SQLite's levels straight through. */
#define LM_NONE       0
#define LM_SHARED     1
#define LM_RESERVED   2
#define LM_PENDING    3
#define LM_EXCLUSIVE  4

#define LM_OK    0
#define LM_BUSY  1

typedef struct LmConn LmConn;
typedef struct LmDb LmDb;

/* One per database file: who holds what. */
struct LmDb {
  int nShared;        /* connections at SHARED or above (an EXCLUSIVE holder counts as one) */
  LmConn *reserved;   /* the connection holding RESERVED or above, if any */
  LmConn *pending;    /* the connection holding PENDING or above, if any */
  LmConn *exclusive;  /* the connection holding EXCLUSIVE, if any */
};

/* One per open connection (sqlite3_file) on that database. */
struct LmConn {
  LmDb *db;
  int level;          /* LM_NONE .. LM_EXCLUSIVE */
};

void lm_db_init(LmDb *db);
void lm_conn_init(LmConn *c, LmDb *db);

/*
** Raise the connection's lock to at least `want`. Returns LM_OK or LM_BUSY.
** A request for EXCLUSIVE that fails because other connections still hold SHARED leaves the
** connection at PENDING, which stops new readers so the existing ones can drain. This is
** what SQLite expects and what its Unix VFS does.
*/
int lm_lock(LmConn *c, int want);

/* Lower the connection's lock to `level`, which must be LM_SHARED or LM_NONE. */
void lm_unlock(LmConn *c, int level);

/* Does any connection hold RESERVED or above? (xCheckReservedLock) */
int lm_reserved(const LmDb *db);

/* Is anything on this database locked at all? Used to decide when the entry can go. */
int lm_idle(const LmDb *db);

/*
** Consistency check for tests: verifies the counters and owner pointers against the
** connections' own levels. Returns NULL if consistent, else a description of the first
** problem found.
*/
const char *lm_check(const LmDb *db, LmConn *const *conns, int nConns);

#endif
