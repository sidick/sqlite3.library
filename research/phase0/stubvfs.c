/* Phase 0 stub VFS: no files (every open fails), so only :memory: databases work.
** Time comes from timer.device's EClock, so volamos --clock-mhz gives reproducible timings. */
#include <string.h>
#include <proto/exec.h>
#include <proto/timer.h>
#include <devices/timer.h>
#include "sqlite3.h"

struct Device *TimerBase;
static struct timerequest timerReq;

static int vOpen(sqlite3_vfs *v, sqlite3_filename n, sqlite3_file *f, int fl, int *o){ f->pMethods = 0; return SQLITE_CANTOPEN; }
static int vDelete(sqlite3_vfs *v, const char *n, int s){ return SQLITE_IOERR_DELETE; }
static int vAccess(sqlite3_vfs *v, const char *n, int fl, int *r){ *r = 0; return SQLITE_OK; }
static int vFull(sqlite3_vfs *v, const char *n, int nOut, char *z){ sqlite3_snprintf(nOut, z, "%s", n); return SQLITE_OK; }
static int vRand(sqlite3_vfs *v, int n, char *z){ memset(z, 0x5a, n); return n; }
static int vSleep(sqlite3_vfs *v, int us){ return us; }
/* milliseconds since an arbitrary Julian day (2026-12-09), advancing with the EClock */
static int vTime64(sqlite3_vfs *v, sqlite3_int64 *p){
  struct EClockVal ev; ULONG hz = ReadEClock(&ev);
  sqlite3_uint64 t = ((sqlite3_uint64)ev.ev_hi << 32) | ev.ev_lo;
  *p = (sqlite3_int64)2461384 * 86400000 + 43200000 + (sqlite3_int64)(t * 1000 / hz);
  return SQLITE_OK; }
static int vTime(sqlite3_vfs *v, double *p){ sqlite3_int64 t; vTime64(v, &t); *p = t / 86400000.0; return SQLITE_OK; }
static sqlite3_vfs stubVfs = { 2, sizeof(sqlite3_file), 256, 0, "stub", 0,
  vOpen, vDelete, vAccess, vFull, 0, 0, 0, 0, vRand, vSleep, vTime, 0, vTime64 };

int sqlite3_os_init(void){
  if( !TimerBase ){
    if( OpenDevice((STRPTR)TIMERNAME, UNIT_ECLOCK, (struct IORequest *)&timerReq, 0) ) return SQLITE_ERROR;
    TimerBase = timerReq.tr_node.io_Device;
  }
  return sqlite3_vfs_register(&stubVfs, 1); }
int sqlite3_os_end(void){ return SQLITE_OK; }
