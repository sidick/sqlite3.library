/*
** Tests for lockmgr.
**
** 1. Scenarios that spell out SQLite's rules.
** 2. A model-based comparison against an independent oracle: each connection is treated as a
**    separate process holding POSIX-style byte-range locks on SQLite's three regions (the
**    PENDING byte, the RESERVED byte and the SHARED range), following the algorithm in SQLite's
**    own os_unix.c. Random operation sequences must give identical results from both.
*/
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "../src/lockmgr.h"

static int nFail, nCheck;
#define CHECK(cond, ...) do{ nCheck++; if(!(cond)){ nFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } }while(0)

/* ---------- 1. scenarios ---------- */

static void invariants(LmDb *db, LmConn *cs, int n, const char *what){
  LmConn *v[16]; int i; const char *e;
  for(i = 0; i < n; i++) v[i] = &cs[i];
  e = lm_check(db, v, n);
  CHECK(e == NULL, "%s: %s", what, e ? e : "");
}

static void scenarios(void){
  LmDb db; LmConn c[4]; int i;
  lm_db_init(&db); for(i = 0; i < 4; i++) lm_conn_init(&c[i], &db);

  /* many readers */
  for(i = 0; i < 4; i++) CHECK(lm_lock(&c[i], LM_SHARED) == LM_OK, "reader %d", i);
  CHECK(db.nShared == 4, "four readers");
  CHECK(!lm_reserved(&db), "no writer yet");

  /* one writer at a time, alongside readers */
  CHECK(lm_lock(&c[0], LM_RESERVED) == LM_OK, "first RESERVED");
  CHECK(lm_lock(&c[1], LM_RESERVED) == LM_BUSY, "second RESERVED is busy");
  CHECK(lm_reserved(&db), "reserved is visible");
  CHECK(c[1].level == LM_SHARED, "failed RESERVED leaves SHARED");

  /* writer cannot commit while readers remain, but keeps PENDING and blocks new readers */
  CHECK(lm_lock(&c[0], LM_EXCLUSIVE) == LM_BUSY, "EXCLUSIVE busy with readers");
  CHECK(c[0].level == LM_PENDING, "failed EXCLUSIVE leaves PENDING");
  { LmConn late; lm_conn_init(&late, &db);
    CHECK(lm_lock(&late, LM_SHARED) == LM_BUSY, "new reader refused while PENDING"); }
  lm_unlock(&c[1], LM_NONE); lm_unlock(&c[2], LM_NONE);
  CHECK(lm_lock(&c[0], LM_EXCLUSIVE) == LM_BUSY, "still one reader left");
  lm_unlock(&c[3], LM_NONE);
  CHECK(lm_lock(&c[0], LM_EXCLUSIVE) == LM_OK, "EXCLUSIVE once readers are gone");
  CHECK(db.exclusive == &c[0] && db.nShared == 1, "exclusive owner");
  CHECK(lm_lock(&c[1], LM_SHARED) == LM_BUSY, "no reader during EXCLUSIVE");

  /* commit: back to SHARED, then readers may come in, then to NONE */
  lm_unlock(&c[0], LM_SHARED);
  CHECK(c[0].level == LM_SHARED && !lm_reserved(&db), "downgrade to SHARED releases writer state");
  CHECK(lm_lock(&c[1], LM_SHARED) == LM_OK, "reader after commit");
  lm_unlock(&c[0], LM_NONE); lm_unlock(&c[1], LM_NONE);
  CHECK(lm_idle(&db), "idle at the end");
  invariants(&db, c, 4, "after scenario 1");

  /* hot journal recovery: SHARED straight to EXCLUSIVE with no RESERVED */
  CHECK(lm_lock(&c[0], LM_SHARED) == LM_OK, "recovery reader");
  CHECK(lm_lock(&c[0], LM_EXCLUSIVE) == LM_OK, "SHARED -> EXCLUSIVE when alone");
  lm_unlock(&c[0], LM_NONE);

  /* two would-be writers: the one that asks for EXCLUSIVE first wins PENDING */
  lm_lock(&c[0], LM_SHARED); lm_lock(&c[1], LM_SHARED);
  CHECK(lm_lock(&c[0], LM_RESERVED) == LM_OK, "0 reserved");
  CHECK(lm_lock(&c[1], LM_EXCLUSIVE) == LM_BUSY, "1 asks EXCLUSIVE, readers present");
  CHECK(c[1].level == LM_PENDING, "1 holds PENDING");
  CHECK(lm_lock(&c[0], LM_EXCLUSIVE) == LM_BUSY, "0 cannot take PENDING from 1");
  CHECK(c[0].level == LM_RESERVED, "0 stays RESERVED");
  lm_unlock(&c[1], LM_NONE);
  CHECK(lm_lock(&c[0], LM_EXCLUSIVE) == LM_OK, "0 proceeds after 1 leaves");
  lm_unlock(&c[0], LM_NONE);
  invariants(&db, c, 4, "after scenario 2");

  /* releasing is idempotent */
  lm_unlock(&c[2], LM_NONE); lm_unlock(&c[2], LM_SHARED); lm_unlock(&c[2], LM_NONE);
  CHECK(lm_idle(&db) && c[2].level == LM_NONE, "unlock on an unlocked connection is a no-op");

  /* a connection that is closed while holding locks (as a reaped client's would be) */
  lm_lock(&c[0], LM_SHARED); lm_lock(&c[0], LM_RESERVED); lm_lock(&c[1], LM_SHARED);
  lm_unlock(&c[0], LM_NONE);
  CHECK(!lm_reserved(&db) && db.nShared == 1, "closing a writer frees its locks");
  lm_unlock(&c[1], LM_NONE);
  CHECK(lm_idle(&db), "idle after cleanup");
}

/* ---------- 2. oracle: separate processes holding byte-range locks ---------- */

enum { RG_PENDING, RG_RESERVED, RG_SHARED, NRG };
enum { R_NONE, R_READ, R_WRITE };
#define MAXC 6
typedef struct { int hold[MAXC][NRG]; int level[MAXC]; int n; } Oracle;

/* Can connection c take `type` on region r, given what the others hold? */
static int can(const Oracle *o, int c, int r, int type){
  int i;
  for(i = 0; i < o->n; i++){
    if( i == c ) continue;
    if( o->hold[i][r] == R_WRITE ) return 0;
    if( o->hold[i][r] == R_READ && type == R_WRITE ) return 0;
  }
  return 1;
}

static int oracle_lock(Oracle *o, int c, int lock){
  int rc = LM_OK;
  if( o->level[c] >= lock ) return LM_OK;
  if( lock == LM_SHARED ){
    if( !can(o, c, RG_PENDING, R_READ) ) return LM_BUSY;
    o->hold[c][RG_PENDING] = R_READ;
    if( can(o, c, RG_SHARED, R_READ) ) o->hold[c][RG_SHARED] = R_READ; else rc = LM_BUSY;
    o->hold[c][RG_PENDING] = R_NONE;                       /* the temporary PENDING lock goes either way */
    if( rc ) return LM_BUSY;
    o->level[c] = LM_SHARED; return LM_OK;
  }
  if( lock == LM_EXCLUSIVE && o->level[c] < LM_PENDING ){
    if( !can(o, c, RG_PENDING, R_WRITE) ) return LM_BUSY;
    o->hold[c][RG_PENDING] = R_WRITE;
    o->level[c] = LM_PENDING;
  }
  if( lock == LM_RESERVED ){
    if( can(o, c, RG_RESERVED, R_WRITE) ) o->hold[c][RG_RESERVED] = R_WRITE; else rc = LM_BUSY;
  }else{ /* EXCLUSIVE */
    int had = o->hold[c][RG_SHARED];
    o->hold[c][RG_SHARED] = R_NONE;                        /* converting our own read lock */
    if( can(o, c, RG_SHARED, R_WRITE) ) o->hold[c][RG_SHARED] = R_WRITE;
    else { o->hold[c][RG_SHARED] = had; rc = LM_BUSY; }
  }
  if( rc == LM_OK ) o->level[c] = lock;
  return rc;
}

static void oracle_unlock(Oracle *o, int c, int lock){
  if( o->level[c] > LM_SHARED ){
    if( o->level[c] == LM_EXCLUSIVE ) o->hold[c][RG_SHARED] = R_READ;
    o->hold[c][RG_PENDING] = R_NONE;
    o->hold[c][RG_RESERVED] = R_NONE;
    o->level[c] = LM_SHARED;
  }
  if( lock == LM_NONE && o->level[c] == LM_SHARED ){
    o->hold[c][RG_SHARED] = R_NONE;
    o->level[c] = LM_NONE;
  }
}

static uint64_t rng = 88172645463325252ULL;
static unsigned rnd(unsigned n){ rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (unsigned)(rng % n); }

static void compare(int nConns, long nOps){
  LmDb db; LmConn cs[MAXC]; LmConn *v[MAXC]; Oracle o; long op; int i;
  lm_db_init(&db); for(i = 0; i < nConns; i++){ lm_conn_init(&cs[i], &db); v[i] = &cs[i]; }
  for(i = 0; i < MAXC; i++){ o.level[i] = 0; for(int r = 0; r < NRG; r++) o.hold[i][r] = R_NONE; }
  o.n = nConns;
  for(op = 0; op < nOps; op++){
    int c = rnd(nConns), kind = rnd(10), want, a, b; const char *e;
    if( kind < 6 ){                       /* lock: only the requests SQLite makes */
      int lv = cs[c].level;
      switch( rnd(3) ){
        case 0: want = LM_SHARED; break;
        case 1: want = LM_RESERVED; if( lv < LM_SHARED ) continue; break;
        default: want = LM_EXCLUSIVE; if( lv < LM_SHARED ) continue; break;
      }
      a = lm_lock(&cs[c], want); b = oracle_lock(&o, c, want);
      if( a != b || cs[c].level != o.level[c] ){
        CHECK(0, "op %ld conn %d lock %d: lockmgr rc=%d level=%d, oracle rc=%d level=%d", op, c, want, a, cs[c].level, b, o.level[c]);
        return;
      }
    }else{                                /* unlock */
      want = rnd(2) ? LM_SHARED : LM_NONE;
      lm_unlock(&cs[c], want); oracle_unlock(&o, c, want);
      if( cs[c].level != o.level[c] ){
        CHECK(0, "op %ld conn %d unlock %d: lockmgr level=%d, oracle level=%d", op, c, want, cs[c].level, o.level[c]);
        return;
      }
    }
    e = lm_check(&db, v, nConns);
    if( e ){ CHECK(0, "op %ld invariant: %s", op, e); return; }
    for(i = 0; i < nConns; i++) if( cs[i].level != o.level[i] ){ CHECK(0, "op %ld levels diverge", op); return; }
    {  /* xCheckReservedLock: some connection above SHARED */
      int any = 0; for(i = 0; i < nConns; i++) if( o.level[i] >= LM_RESERVED ) any = 1;
      if( (lm_reserved(&db) != 0) != (any != 0) ){ CHECK(0, "op %ld reserved check differs", op); return; }
    }
  }
  CHECK(1, "");
  printf("  %d connections, %ld operations: lockmgr and oracle agree\n", nConns, nOps);
}

int main(void){
  scenarios();
  compare(2, 2000000); compare(3, 2000000); compare(5, 2000000);
  printf("%d checks, %d failures\n", nCheck, nFail);
  return nFail != 0;
}
