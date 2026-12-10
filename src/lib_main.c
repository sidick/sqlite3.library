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

/* The system libraries the OS layer uses. (Not mathieeedoubbas.library: src/softfloat.c does the arithmetic.) */
struct ExecBase *SysBase;
struct DosLibrary *DOSBase;

struct Master {
  struct Library lib;
  BPTR seglist;
};

/* Tells one incarnation of a task from the next. AmigaOS reuses a dead task's address at once (the
** next program started from the same shell often gets it), so the address alone cannot say whether
** the opener is still there. exec frees whatever is on a task's tc_MemEntry list when the task is
** removed, so a block we put there is gone exactly when the task is: if our node is still on that
** task's list, it is the same task. */
struct Token {
  struct MemList ml;           /* one entry, describing the payload; exec frees the entry, then this node */
};

struct Opener {
  struct Library lib;          /* must be first */
  struct Master *master;
  struct Task *owner;          /* the program that opened the library */
  struct Token *token;
  ULONG *payload;              /* what the token's entry frees; holds the serial */
  ULONG serial;      /* ours alone, so a node that happens to sit at the same address is not taken for it */
  struct Opener *next;         /* all openers, for the reaper */
  OpenerState state;
};

static struct Opener *gOpeners;
static int plantToken(struct Opener *o);
static void dropToken(struct Opener *o);
static int openerAlive(struct Opener *o);
static struct SignalSemaphore gLock;     /* the opener list and the one-time start-up */
static int gStarted;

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
  RTF_AUTOINIT, LIB_VERSION, NT_LIBRARY, 0, (char *)libName, (char *)libId, (APTR)initTable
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
  amilib_stack_init();
  return base;
}

/* The first Open does the rest, in the caller's own process: it needs dos.library, and the
** process that loads a library from disk is not one to do much in. */
static void reapDead(int atOpen);
static void reapHook(void);
static void reapThunk(void *st);
static int startupBody(void);
struct StartArg { int rc; };
static void startupThunk(void *p){ ((struct StartArg *)p)->rc = startupBody(); }
static int startup(void)
{
  struct StartArg a;
  if( gStarted ) return 1;
  if( !DOSBase && !(DOSBase = (struct DosLibrary *)OpenLibrary("dos.library", 37)) ) return 0;
  amilib_stack_setting();                    /* before the first switch: it sets the stacks' size */
  amilib_run(startupThunk, &a);              /* SQLite's own start-up may be deeper than a 4 KB stack */
  return a.rc;
}
static int startupBody(void)
{
  if( os_config()==SQLITE_OK && sqlite3_initialize()==SQLITE_OK ){
    amivfs_set_reaper(reapHook);
    gStarted = 1;
    return 1;
  }
  CloseLibrary((struct Library *)DOSBase);
  DOSBase = 0;
  return 0;               /* not latched: the next Open tries again (and reads the setting again) */
}

static void freeBase(struct Library *b)
{
  FreeMem((char *)b - b->lib_NegSize, b->lib_NegSize + b->lib_PosSize);
}

static struct Library *LibOpen(struct Library *base __asm("a6"))
{
  struct Master *m = (struct Master *)base;
  struct Opener *o;
  Forbid();
  m->lib.lib_OpenCnt++;                       /* keeps it from being expunged while we work */
  m->lib.lib_Flags &= ~LIBF_DELEXP;
  Permit();
  reapDead(1);                                /* openers that died since: their locks go now (no lock held) */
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
      if( plantToken(o) ){
        o->next = gOpeners;
        gOpeners = o;
      }else{
        freeBase(&o->lib);
        o = 0;
      }
    }else{
      freeBase(&o->lib);
      o = 0;
    }
  }
  ReleaseSemaphore(&gLock);
  if( !o ){ Forbid(); m->lib.lib_OpenCnt--; Permit(); }
  return o ? &o->lib : 0;
}

static BPTR LibExpunge(struct Library *base __asm("a6"));

static ULONG gSerial;

/* The opener is alive if its task is the running one or on the ready or waiting list, and the token
** we planted is still on that task's list. The task lists are walked under Disable: an interrupt's
** Signal moves a task from the waiting list to the ready one, and under Forbid alone a walk that has
** passed the ready list when that happens finds the task on neither (a live opener taken for dead).
** The token list only changes under Forbid; that is enough for the rest. */
static int openerAlive(struct Opener *o)
{
  struct Node *n;
  struct Task *t = o->owner;
  int found, alive = 0;
  Forbid();
  Disable();
  found = SysBase->ThisTask==t;
  for(n=SysBase->TaskReady.lh_Head; !found && n->ln_Succ; n=n->ln_Succ) found = (n==(struct Node *)t);
  for(n=SysBase->TaskWait.lh_Head; !found && n->ln_Succ; n=n->ln_Succ) found = (n==(struct Node *)t);
  Enable();
  if( found ){
    for(n=t->tc_MemEntry.lh_Head; n->ln_Succ; n=n->ln_Succ){
      if( n==(struct Node *)o->token ){ alive = (o->payload[0]==o->serial); break; }
    }
  }
  Permit();
  return alive;
}

/* Put a token on the calling task's list. */
static int plantToken(struct Opener *o)
{
  struct Token *k = (struct Token *)AllocMem(sizeof(*k), MEMF_PUBLIC|MEMF_CLEAR);
  ULONG *payload = (ULONG *)AllocMem(2 * sizeof(ULONG), MEMF_PUBLIC|MEMF_CLEAR);
  if( !k || !payload ){
    if( k ) FreeMem(k, sizeof(*k));
    if( payload ) FreeMem(payload, 2 * sizeof(ULONG));
    return 0;
  }
  k->ml.ml_NumEntries = 1;
  k->ml.ml_ME[0].me_Addr = payload;
  k->ml.ml_ME[0].me_Length = 2 * sizeof(ULONG);
  Forbid();
  payload[0] = o->serial = (ULONG)++gSerial * 2654435761UL ^ (ULONG)k;
  o->token = k;
  o->payload = payload;
  AddTail(&o->owner->tc_MemEntry, &k->ml.ml_Node);
  Permit();
  return 1;
}

/* Take a live opener's token back. A dead one's went with its task. The check and the Remove are
** one Forbid: the owner must not be removed (and the token freed) between them. */
static void dropToken(struct Opener *o)
{
  int mine = 0;
  Forbid();
  if( openerAlive(o) ){ Remove(&o->token->ml.ml_Node); mine = 1; }
  Permit();
  if( mine ){
    FreeMem(o->payload, 2 * sizeof(ULONG));
    FreeMem(o->token, sizeof(*o->token));
  }
}

static void reapThunk(void *st){ amilib_reap((OpenerState *)st, 0); }
static void reapDeadThunk(void *st){ amilib_reap((OpenerState *)st, 1); }
/* Recovery runs in whichever program called OpenLibrary, about a database that is not its own: a disk
** that has gone must not put up a requester in it. */
static void recoverThunk(void *unused)
{
  void *old = os_requesters_off();
  amilib_recover();
  os_requesters_on(old);
}
static void shutdownThunk(void *unused){ amivfs_close_all(); sqlite3_shutdown(); }

/* A program that is killed closes nothing and never calls CloseLibrary. Find openers whose task
** has gone, abandon their connections (releasing their locks, calling none of their code) and drop their
** bases. Then roll back from its journal any write one left open (amilib_recover). One that cannot be yet
** is tried again at a later Open, or at a pass that finds another dead opener; not at every refused lock,
** which come many to the second while a program waits, and one from recovery's own connection. A write under journal_mode=OFF cannot be undone
** (docs/locking.md). Called when a lock is refused and at every Open, with no library lock held. */
static void reapDead(int atOpen)
{
  struct Opener *dead = 0, **pp, *o;
  int found = 0;
  /* Releasing files and recovering are DOS calls, which a plain Task cannot make. It can still OpenLibrary;
  ** the next process to do so reaps instead. (A refused lock is always in a process: it made DOS calls.) */
  if( SysBase->ThisTask->tc_Node.ln_Type!=NT_PROCESS ) return;
  ObtainSemaphore(&gLock);
  for(pp=&gOpeners; (o = *pp)!=0; ){
    if( !openerAlive(o) ){ *pp = o->next; o->next = dead; dead = o; found = 1; }
    else pp = &o->next;
  }
  ReleaseSemaphore(&gLock);
  while( (o = dead)!=0 ){
    struct Master *m = o->master;
    dead = o->next;
    amilib_run(reapDeadThunk, &o->state);
    freeBase(&o->lib);
    /* No expunge check: the count cannot reach zero here. The caller is either an opener (the hook) or
    ** has just counted itself (Open), and an opener is only counted down by being found in the list. */
    Forbid(); m->lib.lib_OpenCnt--; Permit();
  }
  if( (found || atOpen) && amilib_recover_pending() ) amilib_run(recoverThunk, 0);   /* after the whole pass */
}

static void reapHook(void){ reapDead(0); }

static BPTR LibClose(struct Library *base __asm("a6"))
{
  struct Opener *o = (struct Opener *)base, **pp;
  struct Master *m;
  int found = 0, count;
  /* Take it out of the list first. If the reaper got there before us (its task went, and another task
  ** was still holding the base), it has already closed the connections and freed the base: touch nothing. */
  ObtainSemaphore(&gLock);
  for(pp=&gOpeners; *pp; pp=&(*pp)->next){
    if( *pp==o ){ *pp = o->next; found = 1; break; }
  }
  ReleaseSemaphore(&gLock);
  if( !found ) return 0;
  m = o->master;                              /* only now: before this the base may have been freed */
  amilib_run(reapThunk, &o->state);           /* what it left open, rolled back and closed */
  dropToken(o);
  freeBase(&o->lib);
  Forbid();
  count = --m->lib.lib_OpenCnt;               /* the count and the decision are one step: two closers */
  Permit();                                   /* must not both see zero */
  if( count==0 && (m->lib.lib_Flags & LIBF_DELEXP) ) return LibExpunge(&m->lib);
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
    CloseLibrary((struct Library *)DOSBase);
    gStarted = 0;
  }
  amilib_stack_free_all();
  seg = m->seglist;
  Remove(&m->lib.lib_Node);
  freeBase(&m->lib);
  return seg;
}
