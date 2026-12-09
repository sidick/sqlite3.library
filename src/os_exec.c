/*
** SQLite's mutexes and memory on exec: SignalSemaphores and a memory pool. Installed by os_config()
** before sqlite3_initialize(), because SQLite sets both up as the first thing it does.
*/
#include <string.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <proto/exec.h>
#include "osif.h"

#ifdef AMIVFS_TRACE            /* debugging aid */
# include <stdio.h>
# define TR(...) do{ printf("{"); printf(__VA_ARGS__); printf("}"); fflush(stdout); }while(0)
#else
# define TR(...) do{}while(0)
#endif

/* ------------------------------------------------------------------ mutexes */

/* A SignalSemaphore can be obtained repeatedly by the task that holds it, so it serves for SQLite's
** fast and recursive mutexes alike. */
struct sqlite3_mutex { struct SignalSemaphore ss; };

static struct sqlite3_mutex gStatic[16];      /* SQLITE_MUTEX_STATIC_* are ids 2..13 */

/* SQLite calls xMutexInit whenever anyone allocates a static mutex, so it must do nothing that
** could disturb a mutex that is held. The static ones are set up once, in os_config(). */
static int xInit(void){ return SQLITE_OK; }
static int xEnd(void){ return SQLITE_OK; }

static sqlite3_mutex *xAlloc(int id){
  if( id == SQLITE_MUTEX_FAST || id == SQLITE_MUTEX_RECURSIVE ){
    sqlite3_mutex *p = AllocVec(sizeof(*p), MEMF_PUBLIC | MEMF_CLEAR);
    if( p ) InitSemaphore(&p->ss);
    return p;
  }
  return &gStatic[id];
}
static void xFree(sqlite3_mutex *p){ FreeVec(p); }
static void xEnter(sqlite3_mutex *p){ TR("e%d", (int)(p - gStatic)); ObtainSemaphore(&p->ss); TR("E"); }
static int  xTry(sqlite3_mutex *p){ return AttemptSemaphore(&p->ss) ? SQLITE_OK : SQLITE_BUSY; }
static void xLeave(sqlite3_mutex *p){ ReleaseSemaphore(&p->ss); }
static int  xHeld(sqlite3_mutex *p){ return p->ss.ss_NestCount > 0 && p->ss.ss_Owner == FindTask(0); }
static int  xNotHeld(sqlite3_mutex *p){ return !xHeld(p); }

/* ------------------------------------------------------------------ memory */

/* Every block carries its size, which SQLite asks for and FreePooled needs. The 8-byte header
** keeps the block 8-byte aligned. A pool is not safe for concurrent use, so it is guarded. */
static APTR gPool;
static struct SignalSemaphore gPoolLock;

static void *mAlloc(int n){
  ULONG *p;
  TR("a%d", n);
  ObtainSemaphore(&gPoolLock);
  p = AllocPooled(gPool, n + 8);
  ReleaseSemaphore(&gPoolLock);
  TR("=%lx", (unsigned long)p);
  if( !p ) return 0;
  p[0] = n;
  return p + 2;
}
static void mFree(void *x){
  ULONG *p = (ULONG*)x - 2;
  if( !x ) return;
  ObtainSemaphore(&gPoolLock);
  FreePooled(gPool, p, p[0] + 8);
  ReleaseSemaphore(&gPoolLock);
}
static int mSize(void *x){ return x ? (int)((ULONG*)x)[-2] : 0; }
static void *mRealloc(void *x, int n){
  void *y;
  int old;
  if( !x ) return mAlloc(n);
  old = mSize(x);
  if( n <= old ) return x;
  y = mAlloc(n);
  if( y ){ memcpy(y, x, old); mFree(x); }
  return y;
}
static int mRound(int n){ return (n + 7) & ~7; }
static int mInit(void *p){
  gPool = CreatePool(MEMF_PUBLIC, 32768, 16384);
  return gPool ? SQLITE_OK : SQLITE_NOMEM;
}
static void mShutdown(void *p){
  if( gPool ){ DeletePool(gPool); gPool = 0; }
}

int os_config(void){
  static sqlite3_mutex_methods mm = { xInit, xEnd, xAlloc, xFree, xEnter, xTry, xLeave, xHeld, xNotHeld };
  static sqlite3_mem_methods mem = { mAlloc, mFree, mRealloc, mSize, mRound, mInit, mShutdown, 0 };
  int i, rc;
  for(i = 0; i < 16; i++) InitSemaphore(&gStatic[i].ss);
  InitSemaphore(&gPoolLock);
  rc = sqlite3_config(SQLITE_CONFIG_MUTEX, &mm);
  if( rc == SQLITE_OK ) rc = sqlite3_config(SQLITE_CONFIG_MALLOC, &mem);
  return rc;
}
