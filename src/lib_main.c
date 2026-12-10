/* sqlite3.library: the library file's startup, Open, Close and Expunge.
**
** A plain single-data library: one copy of the code and data, seen by every program, so SQLite's
** configuration, its mutexes and the lock table (amivfs.c) exist once. (The usual per-opener
** library templates, libnix's -resident and AmiSSL's startup, give each OpenLibrary its own
** copy of the data, which is exactly wrong here.)
**
** What is per opener is the library base. Open() makes each caller a private clone of the
** base, with the same jump table, carrying that opener's list of connections. Close() closes
** whatever the opener left open. The entry points get the clone in a6 (see lib_entries.c).
*/
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <exec/libraries.h>
#include <exec/execbase.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "amilib.h"
#include "osif.h"
#include "amivfs.h"
#include "version.h"
#include "lib_entries.h"

/* The system libraries the OS layer and libnix's soft-float stubs use. */
struct ExecBase *SysBase;
struct DosLibrary *DOSBase;
struct Library *MathIeeeDoubBasBase;

struct Master {
  struct Library lib;
  BPTR seglist;
};

struct Opener {
  struct Library lib;          /* must be first */
  struct Master *master;
  struct Task *owner;          /* the program that opened the library */
  struct Opener *next;         /* all openers, for the reaper */
  OpenerState state;
};

static struct Opener *gOpeners;
static struct SignalSemaphore gLock;     /* the opener list and the one-time start-up */
static int gStarted, gStartFailed;

OpenerState *amilib_state(void *base){ return base ? &((struct Opener *)base)->state : 0; }

/* -------------------------------------------------------------------------------------- */

extern APTR const amilib_vectors[];
static const char libName[] = "sqlite3.library";
static const char libId[] = LIB_IDSTRING;

/* First in the file, so that a program run by mistake exits at once. */
int amilib_noexec(void){ return -1; }

static struct Library *LibInit(struct Library *base __asm("d0"), BPTR seg __asm("a0"), struct ExecBase *sys __asm("a6"));
static struct Library *LibOpen(struct Library *base __asm("a6"));
static BPTR LibClose(struct Library *base __asm("a6"));
static BPTR LibExpunge(struct Library *base __asm("a6"));
static ULONG LibReserved(void){ return 0; }

static const APTR initTable[4];
extern const struct Resident romTag;

const struct Resident romTag = {
  RTC_MATCHWORD, (struct Resident *)&romTag, (APTR)(&romTag + 1),
  RTF_AUTOINIT, LIB_VERSION, NT_LIBRARY, 0, (STRPTR)libName, (STRPTR)libId, (APTR)initTable
};

/* RTF_AUTOINIT: data size, function table, data initialisation (none), init function. */
static const APTR initTable[4] = {
  (APTR)sizeof(struct Master), (APTR)amilib_vectors, 0, (APTR)LibInit
};

/* The four standard vectors, then the generated ones (build/gen/lib_table.inc). */
APTR const amilib_vectors[] = {
  (APTR)LibOpen, (APTR)LibClose, (APTR)LibExpunge, (APTR)LibReserved,
#include "lib_table.inc"
  (APTR)-1
};

static struct Library *LibInit(struct Library *base __asm("d0"), BPTR seg __asm("a0"), struct ExecBase *sys __asm("a6"))
{
  struct Master *m = (struct Master *)base;
  SysBase = sys;
  m->seglist = seg;
  m->lib.lib_Node.ln_Type = NT_LIBRARY;
  m->lib.lib_Node.ln_Name = (char *)libName;
  m->lib.lib_Flags = LIBF_SUMUSED | LIBF_CHANGED;
  m->lib.lib_Version = LIB_VERSION;
  m->lib.lib_Revision = LIB_REVISION;
  m->lib.lib_IdString = (char *)libId;
  InitSemaphore(&gLock);
  return base;
}

/* The first Open does the rest, in the caller's own process: it needs dos.library, and the
** process that loads a library from disk is not one to do much in. */
static int startupBody(void);
struct StartArg { int rc; };
static void startupThunk(void *p){ ((struct StartArg *)p)->rc = startupBody(); }
static int startup(void)
{
  struct StartArg a;
  if( gStarted ) return 1;
  if( gStartFailed ) return 0;
  amilib_run(startupThunk, &a);              /* SQLite's own start-up may be deeper than a 4 KB stack */
  return a.rc;
}
static int startupBody(void)
{
  DOSBase = (struct DosLibrary *)OpenLibrary("dos.library", 37);
  MathIeeeDoubBasBase = OpenLibrary("mathieeedoubbas.library", 0);
  if( DOSBase && MathIeeeDoubBasBase && os_config()==SQLITE_OK && sqlite3_initialize()==SQLITE_OK ){
    gStarted = 1;
    return 1;
  }
  if( MathIeeeDoubBasBase ){ CloseLibrary(MathIeeeDoubBasBase); MathIeeeDoubBasBase = 0; }
  if( DOSBase ){ CloseLibrary((struct Library *)DOSBase); DOSBase = 0; }
  gStartFailed = 1;
  return 0;
}

static void freeBase(struct Library *b)
{
  FreeMem((char *)b - b->lib_NegSize, b->lib_NegSize + b->lib_PosSize);
}

static struct Library *LibOpen(struct Library *base __asm("a6"))
{
  struct Master *m = (struct Master *)base;
  struct Opener *o;
  m->lib.lib_OpenCnt++;                       /* keeps it from being expunged while we work */
  m->lib.lib_Flags &= ~LIBF_DELEXP;
  ObtainSemaphore(&gLock);
  o = (struct Opener *)MakeLibrary((APTR)amilib_vectors, 0, 0, sizeof(struct Opener), 0);
  if( o ){
    if( startup() ){
      o->lib.lib_Node.ln_Type = NT_LIBRARY;
      o->lib.lib_Node.ln_Name = (char *)libName;
      o->lib.lib_Version = LIB_VERSION;
      o->lib.lib_Revision = LIB_REVISION;
      o->lib.lib_IdString = (char *)libId;
      o->lib.lib_OpenCnt = 1;
      o->master = m;
      o->owner = FindTask(0);
      o->next = gOpeners;
      gOpeners = o;
    }else{
      freeBase(&o->lib);
      o = 0;
    }
  }
  ReleaseSemaphore(&gLock);
  if( !o ) m->lib.lib_OpenCnt--;
  return o ? &o->lib : 0;
}

static BPTR LibExpunge(struct Library *base __asm("a6"));
static void reapThunk(void *st){ amilib_reap((OpenerState *)st); }
static void shutdownThunk(void *unused){ amivfs_close_all(); sqlite3_shutdown(); }

static BPTR LibClose(struct Library *base __asm("a6"))
{
  struct Opener *o = (struct Opener *)base, **pp;
  struct Master *m = o->master;
  amilib_run(reapThunk, &o->state);           /* what it left open, rolled back and closed */
  ObtainSemaphore(&gLock);
  for(pp=&gOpeners; *pp; pp=&(*pp)->next){
    if( *pp==o ){ *pp = o->next; break; }
  }
  ReleaseSemaphore(&gLock);
  freeBase(&o->lib);
  if( --m->lib.lib_OpenCnt==0 && (m->lib.lib_Flags & LIBF_DELEXP) ){
    return LibExpunge(&m->lib);
  }
  return 0;
}

static BPTR LibExpunge(struct Library *base __asm("a6"))
{
  struct Master *m = (struct Master *)base;
  BPTR seg;
  if( m->lib.lib_OpenCnt ){
    m->lib.lib_Flags |= LIBF_DELEXP;
    return 0;
  }
  if( gStarted ){
    amilib_run(shutdownThunk, 0);
    CloseLibrary(MathIeeeDoubBasBase);
    CloseLibrary((struct Library *)DOSBase);
    gStarted = 0;
  }
  amilib_stack_free_all();
  seg = m->seglist;
  Remove(&m->lib.lib_Node);
  freeBase(&m->lib);
  return seg;
}
