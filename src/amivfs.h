#ifndef AMIVFS_H
#define AMIVFS_H

#include "sqlite3.h"

/* Register the VFS. Call from sqlite3_os_init(), after os_config() has run. */
int amivfs_register(int makeDefault);

/*
** Hook for dead-client recovery (Phase 2). Called, with no library locks held, when a lock
** request has failed with SQLITE_BUSY, so that connections belonging to clients that no longer
** exist can be closed and their locks released. The lock request is retried once afterwards.
*/
void amivfs_set_reaper(void (*xReap)(void));

/*
** For programs that link the library statically: release every file at exit. AmigaOS does not close
** a program's files when it ends, so a program that quits (or is stopped) mid-transaction would leave
** its databases locked until the machine is reset. Open transactions are not rolled back here; the
** journal stays on disk and the next opener recovers it. Connections must not be used afterwards.
*/
void amivfs_close_all(void);

/*
** Release one file of a connection that will never be used or closed again (a dead client's, which the
** library abandons rather than close: closing would call into the client's unloaded code). Its locks
** are dropped and the file let go of, as xClose would, without SQLite knowing: an open transaction is
** not rolled back, its journal stays on disk for the next opener to recover. Does nothing for a file
** that is not one of this VFS's, or is already closed.
*/
void amivfs_abandon(sqlite3_file *f);

/* True if the file is one of this VFS's (a journal on disk, not one in memory). */
int amivfs_owns(sqlite3_file *f);

/* For tests: number of files currently open in the table. */
int amivfs_open_files(void);

#endif
