/*
** osif on a POSIX host, for testing the VFS core at speed. Exclusive holds are modelled with
** flock(), so a file the library has open is refused to any other process, as on AmigaOS.
** Also supplies the mutex and memory implementations (os_config) in the same shape the Amiga
** build uses: SQLITE_ZERO_MALLOC plus our own allocator, and our own mutexes.
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "../src/osif.h"

struct OsFile { int fd; int rw; char *path; };
struct OsIdent { char *dir; char *leaf; };

sqlite3_int64 os_max_file(void){ return 0x7fffffffLL; }   /* behave like AmigaOS 3.x */

/* ---- identity: canonical directory plus leaf name ---- */
int os_ident_make(const char *zFull, OsIdent **pp){
  char dir[PATH_MAX], real[PATH_MAX]; const char *slash = strrchr(zFull, '/'); OsIdent *id;
  if( slash ){ size_t n = slash - zFull; if( n == 0 ) n = 1; memcpy(dir, zFull, n); dir[n] = 0; }
  else strcpy(dir, ".");
  if( !realpath(dir, real) ) return OS_NOENT;
  id = malloc(sizeof(*id)); id->dir = strdup(real); id->leaf = strdup(slash ? slash + 1 : zFull);
  *pp = id; return OS_OK;
}
int os_ident_same(const OsIdent *a, const OsIdent *b){
  return !strcmp(a->dir, b->dir) && !strcasecmp(a->leaf, b->leaf);   /* case-insensitive, like AmigaDOS */
}
void os_ident_free(OsIdent *p){ free(p->dir); free(p->leaf); free(p); }

/* ---- files ---- */
static int classify(int e){
  switch( e ){
    case ENOENT: case ENOTDIR: return OS_NOENT;
    case EEXIST: return OS_EXISTS;
    case EWOULDBLOCK: return OS_BUSY;
    case ENOSPC: case EFBIG: case EDQUOT: return OS_FULL;
    case EROFS: case EACCES: case EPERM: return OS_RDONLY;
    default: return OS_IO;
  }
}

/* Tests only: opens, upgrades and closes of a file whose leaf name is os_test_slow_name dwell os_test_slow_us
** first, as on a slow device. os_test_slow_entered counts them as they start; os_test_slow_inside is how many
** are dwelling now. */
const char *os_test_slow_name;
int os_test_slow_us, os_test_slow_entered, os_test_slow_inside;
static void dwell(const char *path){
  const char *n = __atomic_load_n(&os_test_slow_name, __ATOMIC_ACQUIRE), *leaf = strrchr(path, '/');
  if( n && !strcmp(leaf ? leaf + 1 : path, n) ){
    __atomic_add_fetch(&os_test_slow_inside, 1, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&os_test_slow_entered, 1, __ATOMIC_ACQ_REL);
    usleep(__atomic_load_n(&os_test_slow_us, __ATOMIC_RELAXED));
    __atomic_sub_fetch(&os_test_slow_inside, 1, __ATOMIC_ACQ_REL);
  }
}

int os_open(const char *zFull, int rw, int create, int excl, OsFile **pp, sqlite3_int64 *pSize){
  int flags = rw ? O_RDWR : O_RDONLY, fd; struct stat st; OsFile *f;
  dwell(zFull);
  if( create ) flags |= O_CREAT | (excl ? O_EXCL : 0);
  fd = open(zFull, flags, 0644);
  if( fd < 0 ) return classify(errno);
  if( flock(fd, (rw ? LOCK_EX : LOCK_SH) | LOCK_NB) < 0 ){ int e = errno; close(fd); return classify(e); }
  fstat(fd, &st);
  f = malloc(sizeof(*f)); f->fd = fd; f->rw = rw; f->path = strdup(zFull);
  *pp = f; *pSize = st.st_size; return OS_OK;
}
int os_filesize(OsFile *f, sqlite3_int64 *pSize){
  struct stat st;
  if( fstat(f->fd, &st) ) return OS_IO;
  *pSize = st.st_size; return OS_OK;
}
int os_reopen_rw(OsFile *f, sqlite3_int64 *pSize){
  int fd;
  dwell(f->path);
  fd = open(f->path, O_RDWR);
  if( fd < 0 ) return classify(errno);
  close(f->fd);                            /* drops our shared hold... */
  f->fd = fd;
  if( flock(fd, LOCK_EX | LOCK_NB) < 0 ){ flock(fd, LOCK_SH); return OS_BUSY; }   /* ...so take it back */
  f->rw = 1;
  return os_filesize(f, pSize);
}
int os_test_read_delay_us;      /* tests only: dwell inside a read, so a race with it is likely to be hit */
int os_read(OsFile *f, void *buf, int n, sqlite3_int64 off, int *pGot){
  int got = 0, d = __atomic_load_n(&os_test_read_delay_us, __ATOMIC_RELAXED);
  if( d ) usleep(d);
  while( got < n ){
    ssize_t r = pread(f->fd, (char*)buf + got, n - got, off + got);
    if( r < 0 ) return OS_IO;
    if( r == 0 ) break;
    got += (int)r;
  }
  *pGot = got; return OS_OK;
}
int os_write(OsFile *f, const void *buf, int n, sqlite3_int64 off){
  int put = 0;
  while( put < n ){
    ssize_t r = pwrite(f->fd, (const char*)buf + put, n - put, off + put);
    if( r < 0 ) return classify(errno);
    put += (int)r;
  }
  return OS_OK;
}
int os_truncate(OsFile *f, sqlite3_int64 size){ return ftruncate(f->fd, size) ? OS_IO : OS_OK; }
int os_sync(OsFile *f, int full){ return fsync(f->fd) ? OS_IO : OS_OK; }
int os_close(OsFile *f){ dwell(f->path); close(f->fd); free(f->path); free(f); return OS_OK; }

int os_delete(const char *zFull){ return unlink(zFull) ? classify(errno) : OS_OK; }
int os_test_dir_syncs;          /* tests only: how many times os_sync_dir was asked */
int os_sync_dir(const char *zFull){
  char dir[PATH_MAX]; char *slash; int fd, rc;
  __atomic_add_fetch(&os_test_dir_syncs, 1, __ATOMIC_RELAXED);
  if( strlen(zFull) >= sizeof(dir) ) return OS_IO;
  strcpy(dir, zFull);
  if( (slash = strrchr(dir, '/'))!=0 ) *(slash==dir ? slash+1 : slash) = 0; else strcpy(dir, ".");
  if( (fd = open(dir, O_RDONLY))<0 ) return OS_IO;
  rc = fsync(fd);
  close(fd);
  return rc ? OS_IO : OS_OK;
}
int os_exists(const char *zFull, int *p){ struct stat st; *p = stat(zFull, &st) == 0; return OS_OK; }
int os_writable(const char *zFull, int *p){ *p = access(zFull, W_OK) == 0; return OS_OK; }
int os_fullpath(const char *zName, int nOut, char *zOut){
  if( zName[0] == '/' ){ if( (int)strlen(zName) >= nOut ) return OS_IO; strcpy(zOut, zName); return OS_OK; }
  { char cwd[PATH_MAX]; if( !getcwd(cwd, sizeof(cwd)) ) return OS_IO;
    if( (int)(strlen(cwd) + strlen(zName) + 2) > nOut ) return OS_IO;
    sprintf(zOut, "%s/%s", cwd, zName); }
  return OS_OK;
}
int os_tempname(int nOut, char *zOut){
  static int n; const char *d = getenv("TMPDIR"); if( !d ) d = "/tmp";
  snprintf(zOut, nOut, "%s/amivfs-%d-%d.tmp", d, (int)getpid(), __sync_fetch_and_add(&n, 1)); return OS_OK;
}

void os_sleep_ms(int ms){ struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, 0); }
sqlite3_int64 os_time_ms(void){
  struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
  return 24405875LL * 8640000LL + (sqlite3_int64)t.tv_sec * 1000 + t.tv_nsec / 1000000;   /* Julian day of 1970-01-01 is 2440587.5 */
}
void os_random(int n, unsigned char *z){ int i; for(i = 0; i < n; i++) z[i] = (unsigned char)(rand() >> 7); }

/* ---- mutexes: recursive pthread mutexes ---- */
struct sqlite3_mutex { pthread_mutex_t m; };
static sqlite3_mutex gStatic[16];
/* SQLite calls xMutexInit every time anyone allocates a static mutex, so it must be idempotent
** and must never touch a mutex that may be held. The static mutexes are made once, in
** os_config(), before any other thread exists. */
static int xInit(void){ return SQLITE_OK; }
static void initStatic(void){
  int i; pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
  for(i = 0; i < 16; i++) pthread_mutex_init(&gStatic[i].m, &a);
}
static int xEnd(void){ return SQLITE_OK; }
static sqlite3_mutex *xAlloc(int id){
  if( id == SQLITE_MUTEX_FAST || id == SQLITE_MUTEX_RECURSIVE ){
    sqlite3_mutex *p = malloc(sizeof(*p)); pthread_mutexattr_t a;
    pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&p->m, &a); return p;
  }
  return &gStatic[id];
}
static void xFree(sqlite3_mutex *p){ pthread_mutex_destroy(&p->m); free(p); }
static void xEnter(sqlite3_mutex *p){ pthread_mutex_lock(&p->m); }
static int  xTry(sqlite3_mutex *p){ return pthread_mutex_trylock(&p->m) ? SQLITE_BUSY : SQLITE_OK; }
static void xLeave(sqlite3_mutex *p){ pthread_mutex_unlock(&p->m); }

/* ---- memory: malloc with a size header, as SQLITE_ZERO_MALLOC leaves us to supply ---- */
static void *mAlloc(int n){ long *p = malloc(n + 16); if( !p ) return 0; *p = n; return (char*)p + 16; }
static void mFree(void *x){ if( x ) free((char*)x - 16); }
static void *mRealloc(void *x, int n){ long *p; if( !x ) return mAlloc(n); p = realloc((char*)x - 16, n + 16); if( !p ) return 0; *p = n; return (char*)p + 16; }
static int mSize(void *x){ return x ? (int)*(long*)((char*)x - 16) : 0; }
static int mRound(int n){ return (n + 7) & ~7; }
static int mInit(void *p){ return SQLITE_OK; }
static void mShutdown(void *p){}

int os_config(void){
  static sqlite3_mutex_methods mm = { xInit, xEnd, xAlloc, xFree, xEnter, xTry, xLeave, 0, 0 };
  static sqlite3_mem_methods mem = { mAlloc, mFree, mRealloc, mSize, mRound, mInit, mShutdown, 0 };
  int rc;
  initStatic();
  rc = sqlite3_config(SQLITE_CONFIG_MUTEX, &mm);
  if( rc == SQLITE_OK ) rc = sqlite3_config(SQLITE_CONFIG_MALLOC, &mem);
  return rc;
}
