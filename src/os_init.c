/* The hook SQLite calls (SQLITE_OS_OTHER) during sqlite3_initialize(): register our VFS. */
#include "sqlite3.h"
#include "amivfs.h"

int sqlite3_os_init(void){ return amivfs_register(1); }
int sqlite3_os_end(void){ return SQLITE_OK; }
