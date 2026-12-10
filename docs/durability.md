# Durability: what survives a power cut

`tools/test-crash-on-amigaos.sh` cuts the power under a database being written, on Kickstart 3.1 in
Copperline, and checks the database after the reset. This page describes what it does, what it found
on each file system, and what that means for programs.

## The test

`test/crash_test.c` runs at every boot.

- **First boot:** it writes one transaction after another. Each adds one to a counter and one row
  to a log, and the program notes on the host which transactions SQLite reported committed.
- **The cut:** Copperline's disk fault injection cuts the IDE disk after N writes. Every later
  request fails, as it would after a power cut. The machine then gets a cold reset with the disk
  back.
- **Second boot:** the program waits for the volume to be validated, then opens the database,
  which rolls back an interrupted transaction from its journal. It checks three things:
  - `integrity_check` passes
  - the counter equals the number of rows
  - every transaction reported committed is there

It is run for each of FFS, PFS3 and SFS on one RDB disk, at 13 cut points from 40 to 3001 writes (one
to about 150 transactions in). Run it with `WORK` set to the directory `research/phase0/fs-matrix.sh`
built:

    WORK=... tools/test-crash-on-amigaos.sh                    # synchronous=EXTRA, all three
    WORK=... SYNC=FULL FS=SFS0 tools/test-crash-on-amigaos.sh

## Results (Kickstart 3.1, SQLite's default rollback journal)

| File system | Database consistent after the cut | Committed transactions kept |
|---|---|---|
| SFS 1.279 | 13 of 13 | all, with `synchronous=EXTRA`; with `FULL` the last one is sometimes rolled back, as `FULL` allows |
| PFS3 (pfs3aio) | 13 of 13 | all but the commit in flight at the cut, in 4 of 13 |
| FFS 40 (ROM) | when the volume survives | the volume itself is damaged in most runs (below) |

**SQLite has not been found at fault in any run.** Every database that could be read was consistent.
Every loss happened where the file system told SQLite that data was on the disk when it was not.

### FFS

After a cut mid-write, FFS 40 usually leaves its own structures inconsistent. xdftool reports, for
example, a file whose block count does not match its header. The 3.1 validator cannot repair that, and
the volume stays "not validated": readable, but every write is refused. In 10 of 13 runs the volume
did not validate. In 5 of those the database could not even be read (a disk I/O error from the file
system). In the 3 that did validate, one database was complete and two lacked the last commit:
FFS 40's flush returns before the data is written (`docs/locking.md`, Sync).

This is FFS, not SQLite. Do not keep a database you care about on FFS under 3.1.

### PFS3 and SFS: a flush that says "done" when the disk failed

A small probe makes this visible: write 2 KB, send `ACTION_FLUSH`, close, repeat, with the disk cut
partway through.

- **PFS3:** a flush that began before the cut and whose writes then failed still returned success.
  After that the handler hangs.
- **SFS:** from the cut on, every write, flush and close returned success, while nothing more reached
  the disk.

SQLite trusts the flush. That is all a program can do: its commit is durable only if the flush
before it was. So on PFS3, the transaction being committed at the moment of the cut can be reported
committed and then be missing after the reboot. The database is still consistent, and only that one
transaction is lost. SFS behaves the same way in the probe, but lost no transaction in these runs.

Both are file-system bugs, to be reported upstream (see "To report" below).

## What the library does

- **Every sync is `ACTION_FLUSH` to the file system** (`os_sync`). Its reply is checked: a refusal is
  an I/O error, and the commit fails. The exception is FFS before V43 (DosType `DOS\0` to `DOS\7` on
  3.1), whose reply is junk.
- **`synchronous=EXTRA` makes the commit itself durable.** In SQLite's default journal mode, deleting
  the journal is what commits a transaction. With `EXTRA`, SQLite asks for that deletion to be made
  durable, and the library sends the file system holding the journal an `ACTION_FLUSH` after deleting
  it (`os_sync_dir`). With `FULL`, the default, the last transaction can be rolled back after a power
  cut. SFS shows both cases.

For a program that must not lose a transaction it was told was committed: use
`PRAGMA synchronous=EXTRA`, and keep the database on SFS or PFS3, not FFS.

## To report upstream

These are not ours to fix (the project does not patch other people's code):

- **PFS3 (pfs3aio):** `ACTION_FLUSH` returns DOSTRUE although device writes made during it failed
  (`not ready`); the handler then hangs instead of failing later requests.
- **SFS 1.279:** after the device starts failing every request, `Write`, `ACTION_FLUSH` and `Close`
  all keep returning success.
- **FFS 40:** known and long fixed (V43): the flush does not wait, and a cut mid-write can leave a
  volume the validator cannot repair.
