/* Running SQLite on a stack of the library's own.
**
** Programs started from the Shell have 4 KB of stack unless the user raised it, and SQLite needs
** more: under 5 KB for ordinary statements, but nesting costs 260 to 510 bytes per level, up to 71 KB
** at the depth limits (docs/stack.md). Entry points that can go deep (the generated ones marked "deep")
** call amilib_switch(); if it says so, amilib_run() calls the real function on a library stack.
**
** The stacks are blocks of exec memory, kept for reuse: one is in use per task that is inside the
** library on a short stack, so several tasks can be. A callback that a program supplies runs on the
** same stack, and a library call made from it sees that and carries on rather than switching again.
** The switch itself is in assembly: C cannot be trusted to keep its locals off the stack that is
** being replaced (and GCC 16 has been seen to drop the stores such code depends on).
*/
#include "amilib.h"

#ifndef __mc68000__
/* Host build, for the ABI test: set AMILIB_FORCE_SWITCH to send every deep call through the thunks. */
#include <stdlib.h>
int amilib_switch(void){ static int v = -1; if( v<0 ) v = getenv("AMILIB_FORCE_SWITCH")!=0; return v; }
void amilib_run(void (*fn)(void *), void *arg){ fn(arg); }
void amilib_stack_free_all(void){}
void amilib_stack_init(void){}
void amilib_stack_setting(void){}
#else

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <exec/execbase.h>
#include <exec/semaphores.h>
#include <dos/dosextens.h>
#include <dos/var.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "osif.h"

extern struct ExecBase *SysBase;

#define STACK_MAGIC  0x53514C53UL          /* "SQLS", in the lowest words of a library stack */

/* How much stack a caller must have free for the library not to switch: the library's own stack size
** and a margin, so a caller that could hold the worst case stays where it is. */
#define DEFAULT_SIZE (128UL * 1024)        /* what SQLite needs at the compiled depth limits, with room */
#define MAX_SIZE     (4096UL * 1024)
ULONG amilib_stack_size = DEFAULT_SIZE;
#define MARGIN       (16UL * 1024)
#define NESTED_MIN   (16UL * 1024)         /* on a library stack already: switch again only below this */

struct StackBlock {
  struct StackBlock *next;
  ULONG size;
};
#define HEADER ((ULONG)((sizeof(struct StackBlock) + 15) & ~15UL))

static struct StackBlock *gFree;
static struct SignalSemaphore gStackLock;

/* Called once, from the library's init, before anyone can be inside it. */
void amilib_stack_init(void){ InitSemaphore(&gStackLock); }

/* The setting ENV:sqlite3/stack: the size of the library's stacks, in bytes or with K or M after the
** number. Callbacks a program gives SQLite (functions, collations, virtual tables) run on that stack,
** so a program whose callbacks need a lot can ask for more. Less than the default is not taken: the
** default is what SQLite itself needs at its compiled limits. Read once, at start-up, before any
** switch; a change takes effect when the library is next loaded. Needs DOSBase. It runs on the
** caller's stack (the size is what the switch needs to know), which is fine: GetVar is what every
** Shell command calls on a 4 KB stack. Callers must be processes; a task gets the default. */
void amilib_stack_setting(void)
{
  char buf[16], *p = buf;
  ULONG n = 0;
  LONG len;
  void *old;
  amilib_stack_size = DEFAULT_SIZE;           /* a retried start-up reads it afresh */
  if( SysBase->ThisTask->tc_Node.ln_Type!=NT_PROCESS ) return;
  old = os_requesters_off();                  /* no ENV: assigned is "no setting", not a requester */
  len = GetVar((CONST_STRPTR)"sqlite3/stack", (STRPTR)buf, sizeof(buf), GVF_GLOBAL_ONLY);
  os_requesters_on(old);
  if( len <= 0 ) return;
  while( *p==' ' || *p=='\t' ) p++;
  if( *p<'0' || *p>'9' ) return;
  while( *p>='0' && *p<='9' && n <= MAX_SIZE ) n = n*10 + (ULONG)(*p++ - '0');
  if( *p=='k' || *p=='K' ){ if( n > MAX_SIZE/1024 ) return; n *= 1024; p++; }
  else if( *p=='m' || *p=='M' ){ if( n > MAX_SIZE/(1024*1024) ) return; n *= 1024*1024; p++; }
  while( *p==' ' || *p=='\t' || *p=='\r' || *p=='\n' ) p++;
  if( *p || n > MAX_SIZE ) return;            /* not a size we understand: keep the default */
  if( n > DEFAULT_SIZE ) amilib_stack_size = (n + 15) & ~15UL;
}

static ULONG freeStack(void)
{
  struct Task *t = SysBase->ThisTask;
  char here;
  return (ULONG)&here - (ULONG)t->tc_SPLower;
}

static int onLibraryStack(void)
{
  ULONG *lower = (ULONG *)SysBase->ThisTask->tc_SPLower;
  return lower[0]==STACK_MAGIC && lower[1]==(STACK_MAGIC ^ (ULONG)lower);
}

int amilib_switch(void)
{
  ULONG f = freeStack();
  if( onLibraryStack() ) return f < NESTED_MIN;
  return f < amilib_stack_size + MARGIN;
}

static struct StackBlock *newBlock(ULONG size)
{
  struct StackBlock *b = (struct StackBlock *)AllocMem(HEADER + size, MEMF_PUBLIC);
  if( b ){
    ULONG *lower = (ULONG *)((char *)b + HEADER);
    b->size = size;
    lower[0] = STACK_MAGIC;
    lower[1] = STACK_MAGIC ^ (ULONG)lower;
  }
  return b;
}

/* A block of the given size from those kept, or a new one. Kept blocks of a size no longer used (made
** before a retried start-up read a different setting) are freed on the way. */
static struct StackBlock *getBlock(ULONG size)
{
  struct StackBlock *b, **pp, *stale = 0;
  ObtainSemaphore(&gStackLock);
  for(pp=&gFree; (b = *pp)!=0; ){
    if( b->size==size ){ *pp = b->next; break; }
    if( b->size!=amilib_stack_size && b->size!=DEFAULT_SIZE ){ *pp = b->next; b->next = stale; stale = b; }
    else pp = &b->next;
  }
  ReleaseSemaphore(&gStackLock);
  while( stale ){ struct StackBlock *n = stale->next; FreeMem(stale, HEADER + stale->size); stale = n; }
  return b ? b : newBlock(size);
}

/* A stack for a caller that has `have` bytes of its own, or 0 to stay where it is (it has as much, or
** there is no memory). If a stack of the size set cannot be had, the default size is the fall-back, for
** this call only: SQLite's own needs fit in it, and the caller's stack may be 4 KB. Kept blocks of both
** sizes are reused. */
static struct StackBlock *takeBlock(ULONG have)
{
  struct StackBlock *b;
  if( have >= amilib_stack_size ) return 0;
  if( (b = getBlock(amilib_stack_size))!=0 ) return b;
  if( amilib_stack_size > DEFAULT_SIZE && have < DEFAULT_SIZE ) return getBlock(DEFAULT_SIZE);
  return 0;
}

static void giveBlock(struct StackBlock *b)
{
  ObtainSemaphore(&gStackLock);
  b->next = gFree;
  gFree = b;
  ReleaseSemaphore(&gStackLock);
}

/* Called when the library is expunged, with no one inside it. */
void amilib_stack_free_all(void)
{
  struct StackBlock *b;
  while( (b = gFree)!=0 ){ gFree = b->next; FreeMem(b, HEADER + b->size); }
}

/* void amilib_stackcall(void (*fn)(void *), void *arg, struct StackSwapStruct *ss)
** Swaps to the stack in ss, calls fn(arg) on it and swaps back. StackSwap() is LVO -732; it may use
** d0, d1, a0 and a1 and leaves the others alone, so fn, arg and ss ride in a2, a3 and d2. */
void amilib_stackcall(void (*fn)(void *), void *arg, struct StackSwapStruct *ss);
__asm__(
  ".text\n"
  ".even\n"
  ".globl _amilib_stackcall\n"
  "_amilib_stackcall:\n"
  "  movem.l d2/a2-a3/a6,-(sp)\n"
  "  move.l 20(sp),a2\n"
  "  move.l 24(sp),a3\n"
  "  move.l 28(sp),d2\n"
  "  move.l _SysBase,a6\n"
  "  move.l d2,a0\n"
  "  jsr -732(a6)\n"
  "  move.l a3,-(sp)\n"
  "  jsr (a2)\n"
  "  addq.l #4,sp\n"
  "  move.l _SysBase,a6\n"
  "  move.l d2,a0\n"
  "  jsr -732(a6)\n"
  "  movem.l (sp)+,d2/a2-a3/a6\n"
  "  rts\n"
);

void amilib_run(void (*fn)(void *), void *arg)
{
  struct StackBlock *b = takeBlock(freeStack());
  struct StackSwapStruct ss;
  if( !b ){ fn(arg); return; }                 /* enough here already, or no memory: carry on here */
  ss.stk_Lower = (APTR)((char *)b + HEADER);
  ss.stk_Upper = (ULONG)ss.stk_Lower + b->size;
  ss.stk_Pointer = (APTR)ss.stk_Upper;
  amilib_stackcall(fn, arg, &ss);
  giveBlock(b);
}

#endif
