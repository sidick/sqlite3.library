#ifndef VERSION_H
#define VERSION_H
/* The version is SQLite's minor number, so OpenLibrary("sqlite3.library", 55) asks for SQLite 3.55 or later.
** The revision is the library's own: 0 for the first release on a minor version, then one more for each. */
#define LIB_VERSION  55
#define LIB_REVISION 0
#define LIB_STR2(x) #x
#define LIB_STR(x) LIB_STR2(x)
#define LIB_IDSTRING "sqlite3.library " LIB_STR(LIB_VERSION) "." LIB_STR(LIB_REVISION) " (SQLite " SQLITE_VERSION ")"   /* needs sqlite3.h */
#if defined(SQLITE_VERSION_NUMBER) && SQLITE_VERSION_NUMBER / 1000 != 3000 + LIB_VERSION
# error "LIB_VERSION is not the minor version of this SQLite"
#endif
#endif
