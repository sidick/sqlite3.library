/* notes: keeps one-line notes in an SQLite database. An example client of sqlite3.library.
**
**   notes FILE add TEXT      adds a note, and makes FILE if it is not there
**   notes FILE list [WORD]   lists the notes, or those with WORD in them
**   notes FILE delete ID     deletes one
**
** Two Shells can use one FILE at once: the library locks it between programs.
**
** To build it, from the drawer the archive unpacks to (the one with README.txt in it):
**
**   m68k-amigaos-gcc -noixemul -m68020 -O2 -IDeveloper/include -o notes Developer/examples/notes.c -LDeveloper/lib -lsqlite3
**
** libsqlite3.a opens sqlite3.library before main() and closes it at exit, so everything here is SQLite's standard
** API. A program that calls OpenLibrary() itself differs only in that: see "Writing programs" in README.txt.
*/
#include <stdio.h>
#include <dos/dos.h>
#include <string.h>
#include <sqlite3.h>

/* Prepares one statement, and binds one text to its ?1 if there is one. Returns 0 if that fails. SQLite expects
** text to be UTF-8. This stores what the Shell gave it, which is the same thing for plain ASCII only. */
static sqlite3_stmt *prepare(sqlite3 *db, const char *sql, const char *text)
{
  sqlite3_stmt *st;
  if( sqlite3_prepare_v2(db, sql, -1, &st, 0)!=SQLITE_OK ) return 0;
  if( text && sqlite3_bind_text(st, 1, text, -1, SQLITE_TRANSIENT)!=SQLITE_OK ){
    sqlite3_finalize(st);
    return 0;
  }
  return st;
}

/* Each command returns SQLITE_OK, or the error. sqlite3_finalize() returns the error its statement stopped with. */
static int add(sqlite3 *db, const char *text)
{
  sqlite3_stmt *st;
  int rc = sqlite3_exec(db,
      "CREATE TABLE IF NOT EXISTS note(id INTEGER PRIMARY KEY, added TEXT DEFAULT CURRENT_TIMESTAMP, text TEXT)", 0, 0, 0);
  if( rc!=SQLITE_OK ) return rc;
  st = prepare(db, "INSERT INTO note(text) VALUES(?1)", text);
  if( !st ) return sqlite3_errcode(db);
  sqlite3_step(st);
  rc = sqlite3_finalize(st);
  if( rc==SQLITE_OK ) printf("added note %d\n", (int)sqlite3_last_insert_rowid(db));
  return rc;
}

static int list(sqlite3 *db, const char *word)
{
  sqlite3_stmt *st = prepare(db, word ? "SELECT id, added, text FROM note WHERE instr(lower(text), lower(?1)) ORDER BY id"
                                      : "SELECT id, added, text FROM note ORDER BY id", word);
  if( !st ) return sqlite3_errcode(db);
  while( sqlite3_step(st)==SQLITE_ROW ){
    printf("%4d  %s  %s\n", sqlite3_column_int(st, 0), sqlite3_column_text(st, 1), sqlite3_column_text(st, 2));
  }
  return sqlite3_finalize(st);
}

static int delete(sqlite3 *db, const char *id)
{
  sqlite3_stmt *st = prepare(db, "DELETE FROM note WHERE id = ?1", id);
  int rc;
  if( !st ) return sqlite3_errcode(db);
  sqlite3_step(st);
  rc = sqlite3_finalize(st);
  if( rc==SQLITE_OK ) printf(sqlite3_changes(db) ? "deleted note %s\n" : "there is no note %s\n", id);
  return rc;
}

int main(int argc, char **argv)
{
  sqlite3 *db;
  const char *arg = argc>3 ? argv[3] : 0;
  int (*command)(sqlite3*, const char*) = 0;
  int rc;

  if( argc==4 && strcmp(argv[2], "add")==0 ) command = add;
  if( (argc==3 || argc==4) && strcmp(argv[2], "list")==0 ) command = list;
  if( argc==4 && strcmp(argv[2], "delete")==0 ) command = delete;
  if( !command || !argv[1][0] ){               /* SQLite takes an empty name for a temporary database */
    printf("usage: notes FILE add TEXT | list [WORD] | delete ID\n");
    return RETURN_ERROR;
  }

  /* Only add makes a new database, so that a mistyped FILE is an error for the others. */
  rc = sqlite3_open_v2(argv[1], &db, SQLITE_OPEN_READWRITE | (command==add ? SQLITE_OPEN_CREATE : 0), 0);
  if( rc==SQLITE_OK ){
    sqlite3_busy_timeout(db, 5000);          /* wait up to 5 seconds while another program is writing */
    rc = sqlite3_exec(db, "PRAGMA synchronous=EXTRA", 0, 0, 0);  /* safest in a power cut: see Docs/durability.md */
  }
  if( rc==SQLITE_OK ) rc = command(db, arg);
  if( rc!=SQLITE_OK ) printf("notes: %s: %s\n", argv[1], sqlite3_errmsg(db));
  sqlite3_close(db);                         /* also needed when the open failed */
  return rc==SQLITE_OK ? RETURN_OK : RETURN_ERROR;
}
