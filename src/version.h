#ifndef VERSION_H
#define VERSION_H
/* The version is SQLite's minor number, so OpenLibrary("sqlite3.library", 55) asks for SQLite 3.55 or later.
** The revision is the library's own: 0 for the first release on a minor version, then one more for each.
** The date is the release's, as day.month.year with no leading zeros. */
#define LIB_VERSION  55
#define LIB_REVISION 0
#define LIB_DATE     "22.12.2026"
#define LIB_STR2(x) #x
#define LIB_STR(x) LIB_STR2(x)
/* What follows the name in an ID or $VER string. Needs sqlite3.h. */
#define LIB_VERSTRING LIB_STR(LIB_VERSION) "." LIB_STR(LIB_REVISION) " (" LIB_DATE ") SQLite " SQLITE_VERSION
#define LIB_IDSTRING "sqlite3.library " LIB_VERSTRING
#if defined(SQLITE_VERSION_NUMBER) && SQLITE_VERSION_NUMBER / 1000 != 3000 + LIB_VERSION
# error "LIB_VERSION is not the minor version of this SQLite"
#endif
#endif
