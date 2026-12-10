/* The link library's auto-open: libnix opens sqlite3.library before main and closes it after exit.
** sfdc's version puts the library on libnix's own list, which opens every library at one version
** (__oslibversion) and so would accept an older sqlite3.library without the newer entries. This one asks
** for the version the link library was built from, at the same place in start-up and exit. */
#include <stabs.h>
#include <stdlib.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "version.h"

#define STR_(x) #x
#define STR(x) STR_(x)

struct Library *SQLite3Base;

void __sqlite3_autoopen(void)
{
  struct Library *dos;
  static const char msg[] = "This program needs version " STR(LIB_VERSION) " of sqlite3.library\n";
  if( (SQLite3Base = OpenLibrary((CONST_STRPTR)"sqlite3.library", LIB_VERSION)) ) return;
  if( (dos = OpenLibrary((CONST_STRPTR)"dos.library", 33)) ){
    struct Library *DOSBase = dos;
    BPTR out = Output();
    if( out ) Write(out, (APTR)msg, sizeof(msg)-1);
    CloseLibrary(dos);
  }
  exit(20);
}

void __sqlite3_autoclose(void)
{
  if( SQLite3Base ){ CloseLibrary(SQLite3Base); SQLite3Base = 0; }
}

/* -79 is libnix's own priority for the libraries it opens (__initlibraries) */
ADD2INIT(__sqlite3_autoopen, -79);
ADD2EXIT(__sqlite3_autoclose, -79);
