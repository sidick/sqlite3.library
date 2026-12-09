#include <stddef.h>
#include "lockmgr.h"

void lm_db_init(LmDb *db){
  db->nShared = 0;
  db->reserved = db->pending = db->exclusive = NULL;
}

void lm_conn_init(LmConn *c, LmDb *db){
  c->db = db;
  c->level = LM_NONE;
}

int lm_lock(LmConn *c, int want){
  LmDb *db = c->db;
  if( c->level >= want ) return LM_OK;

  switch( want ){
    case LM_SHARED:
      /* A pending or exclusive holder is waiting for readers to drain: no new ones. */
      if( db->pending || db->exclusive ) return LM_BUSY;
      db->nShared++;
      c->level = LM_SHARED;
      return LM_OK;

    case LM_RESERVED:
      /* Only a reader may become the writer, and there is only ever one. A connection waiting
      ** at PENDING does not stop this: SQLite's Unix VFS locks the RESERVED byte on its own. */
      if( c->level < LM_SHARED ) return LM_BUSY;
      if( db->reserved || db->exclusive ) return LM_BUSY;
      db->reserved = c;
      c->level = LM_RESERVED;
      return LM_OK;

    case LM_PENDING:
      if( c->level < LM_SHARED ) return LM_BUSY;
      if( (db->pending && db->pending != c) || db->exclusive ) return LM_BUSY;
      db->pending = c;
      c->level = LM_PENDING;
      return LM_OK;

    case LM_EXCLUSIVE:
      if( c->level < LM_SHARED ) return LM_BUSY;
      /* Go through PENDING so new readers are held off while the others finish. */
      if( (db->pending && db->pending != c) || (db->exclusive && db->exclusive != c) ){
        return LM_BUSY;
      }
      db->pending = c;
      if( c->level < LM_PENDING ) c->level = LM_PENDING;
      if( db->nShared > 1 ) return LM_BUSY;   /* readers remain; keep PENDING and retry later */
      db->exclusive = c;
      c->level = LM_EXCLUSIVE;
      return LM_OK;
  }
  return LM_BUSY;
}

void lm_unlock(LmConn *c, int level){
  LmDb *db = c->db;
  if( c->level > LM_SHARED ){
    if( db->exclusive == c ) db->exclusive = NULL;
    if( db->pending == c ) db->pending = NULL;
    if( db->reserved == c ) db->reserved = NULL;
    c->level = LM_SHARED;
  }
  if( level == LM_NONE && c->level == LM_SHARED ){
    db->nShared--;
    c->level = LM_NONE;
  }
}

int lm_reserved(const LmDb *db){
  return db->reserved != NULL || db->pending != NULL || db->exclusive != NULL;
}

int lm_idle(const LmDb *db){
  return db->nShared == 0;
}

const char *lm_check(const LmDb *db, LmConn *const *conns, int nConns){
  int i, nShared = 0, nRes = 0, nPend = 0, nExcl = 0;
  for(i = 0; i < nConns; i++){
    const LmConn *c = conns[i];
    if( c->db != db ) continue;
    if( c->level < LM_NONE || c->level > LM_EXCLUSIVE ) return "level out of range";
    if( c->level >= LM_SHARED ) nShared++;
    if( c->level == LM_EXCLUSIVE ){
      nExcl++;
      if( db->exclusive != c ) return "EXCLUSIVE connection is not the exclusive owner";
    }
    if( c->level >= LM_PENDING && db->pending != c ) return "PENDING connection is not the pending owner";
    if( c->level == LM_RESERVED && db->reserved != c ) return "RESERVED connection is not the reserved owner";
  }
  if( nShared != db->nShared ) return "nShared does not match connections at SHARED or above";
  if( db->exclusive ){
    nExcl = 1;
    if( db->exclusive->level != LM_EXCLUSIVE ) return "exclusive owner is not at EXCLUSIVE";
    if( db->nShared != 1 ) return "EXCLUSIVE held while other connections hold SHARED";
    if( db->pending != db->exclusive ) return "EXCLUSIVE owner does not also hold PENDING";
  }
  if( db->pending ){
    nPend = 1;
    if( db->pending->level < LM_SHARED ) return "pending owner holds no lock";
  }
  if( db->reserved ){
    nRes = 1;
    if( db->reserved->level < LM_RESERVED ) return "reserved owner below RESERVED";
  }
  if( nExcl > 1 || nPend > 1 || nRes > 1 ) return "more than one owner";
  return NULL;
}
