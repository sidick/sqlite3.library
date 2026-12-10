/*
** osif: the few operating system services the VFS core needs.
**
** The core (amivfs.c) holds all the policy: the table of open files, locking, growing files with
** zeros, size caching. This interface is what differs between platforms. os_dos.c implements it
** on AmigaDOS; test/os_posix.c implements it on a POSIX host so the core can be tested at speed.
**
** All functions return OS_OK or one of the OS_* classes below; the core maps those to SQLite
** result codes. Names passed in are full path names.
*/
#ifndef OSIF_H
#define OSIF_H

#include "sqlite3.h"

#define OS_OK      0
#define OS_NOENT   1   /* does not exist */
#define OS_BUSY    2   /* in use by something outside the library */
#define OS_EXISTS  3   /* exists, and creating exclusively was asked for */
#define OS_FULL    4   /* no space, or past the largest file this system can hold */
#define OS_RDONLY  5   /* write protected: volume, or file */
#define OS_IO      6   /* anything else */

typedef struct OsFile OsFile;     /* an open file; defined by the platform */
typedef struct OsIdent OsIdent;   /* what makes two names the same file; defined by the platform */

/* AmigaDOS only, not part of the VFS interface: DOS requesters off for the calling process, and back
** (os_dos.c). */
void *os_requesters_off(void);
void os_requesters_on(void *old);

/* Largest file the platform can hold. 2 GB - 1 on AmigaOS 3.x, which has no 64-bit file calls. */
sqlite3_int64 os_max_file(void);

/*
** Called once, before sqlite3_initialize(): install the mutex and memory implementations with
** sqlite3_config(). Cannot be done from sqlite3_os_init, which runs after both are in use.
*/
int os_config(void);

/* Identity. A name is the same file as another if their directories are the same and the leaf
** names match by the platform's rules (case-insensitive on AmigaOS). OS_NOENT if the directory
** does not exist. */
int  os_ident_make(const char *zFull, OsIdent **pp);
int  os_ident_same(const OsIdent *a, const OsIdent *b);
void os_ident_free(OsIdent *p);

/*
** Open a file. rw=1 takes an exclusive hold that keeps every other program out; rw=0 takes a
** shared hold. create creates a missing file (rw must be set); excl with create fails with
** OS_EXISTS if the file is there. *pSize receives the size.
*/
int os_open(const char *zFull, int rw, int create, int excl, OsFile **pp, sqlite3_int64 *pSize);

/*
** Turn a shared hold into an exclusive one. OS_BUSY if another program has it meanwhile, OS_RDONLY if
** it turns out to be write protected. The caller must keep every other user of f out for the duration
** (the handle is replaced). On success *pSize receives the size: for an instant the file was unheld, so
** it may have changed. On failure its value is undefined and the caller must re-read the size. On failure the shared hold
** is restored if it can be; if it cannot, calls on the file try again to get it and return OS_IO until
** they can.
*/
int os_reopen_rw(OsFile *f, sqlite3_int64 *pSize);

/* The size of an open file, from the file system (used to repair the cached size after a failed write). */
int os_filesize(OsFile *f, sqlite3_int64 *pSize);

int os_read(OsFile *f, void *buf, int n, sqlite3_int64 off, int *pGot);
int os_write(OsFile *f, const void *buf, int n, sqlite3_int64 off);   /* off must not be past the end */
int os_truncate(OsFile *f, sqlite3_int64 size);                        /* shrink only */
int os_sync(OsFile *f, int full);
int os_close(OsFile *f);

int os_delete(const char *zFull);                     /* OS_NOENT if missing, OS_BUSY if in use */
int os_sync_dir(const char *zFull);                   /* make a deletion in zFull's directory durable */
int os_exists(const char *zFull, int *pExists);       /* in use by someone counts as existing */
int os_writable(const char *zFull, int *pWritable);
int os_fullpath(const char *zName, int nOut, char *zOut);
int os_tempname(int nOut, char *zOut);

void os_sleep_ms(int ms);
sqlite3_int64 os_time_ms(void);                       /* milliseconds since Julian day 0 (SQLite's epoch) */
void os_random(int n, unsigned char *z);

#endif
