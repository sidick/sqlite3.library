# Durability: what survives a power cut

`tools/test-crash-on-amigaos.sh` cuts the power under a database being written, on Kickstart 3.1 in
Copperline, and checks the database after the reset. This page describes what it does, what it found
on each file system, and what that means for programs.

## The test

`test/crash_test.c` runs at every boot.

- **First boot:** it writes one transaction after another. Each adds one to a counter and one row
  to a log, and the program notes on the host which transactions SQLite reported committed.
- **The cut:** Copperline's disk fault injection cuts the disk after N writes. Every later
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
    WORK=... TARGET=ide tools/test-crash-on-amigaos.sh         # the disk on the A1200's IDE

By default the disk is on Copperline's `copperhf.device`, a driver that reports failed writes, and any
lost commit fails the run: this is where the library's flushing is judged. `TARGET=ide` puts the same
disk image on the A1200's IDE, through the ROM's `scsi.device`, which does not report them (below).
There only consistency is judged, and lost commits are counted as the file system's (`LIARS`).

## Results (Kickstart 3.1, SQLite's default rollback journal)

One RDB disk with FFS, PFS3 (pfs3aio 19.2) and SFS partitions, and one build of the library, 13 cuts
for each file system and setting, through the ROM's `scsi.device` on the A1200's IDE and through
`copperhf.device`, which reports failed writes. Each cell counts runs out of 13:

| File system | `EXTRA`, ROM `scsi.device` | `EXTRA`, `copperhf.device` | `FULL`, ROM `scsi.device` | `FULL`, `copperhf.device` |
|---|---|---|---|---|
| SFS 1.279 | 1 commit lost: 9 runs | none lost | last rolled back: 10 runs; 2 lost: 3 runs | last rolled back: 7 runs |
| PFS3 (pfs3aio) | 1 commit lost: 4 runs | none lost | last rolled back: 6 runs | last rolled back: 3 runs |
| FFS 40 (ROM) | volume damaged in most runs (below) | the same | the same | the same |

Every SFS and PFS3 database was consistent after every cut. Under `FULL` the last commit may be rolled
back after a cut on any device ("What the library does" below); only the other losses are a commit
reported and then missing. All of those were behind the ROM's `scsi.device`. **Behind
`copperhf.device`, SFS and PFS3 with `EXTRA` kept every transaction reported committed.** On FFS the
volume validated in 6 of the 26 `copperhf.device` runs (4 `EXTRA`, 2 `FULL`), and none of those lost a
reported commit.

How many commits are lost behind the ROM's driver varies with the build of the library, since a change
in its code moves where in a commit each cut lands: with `EXTRA`, earlier builds lost PFS3's last commit
in 4 to 5 of 13 and SFS's in 0 to 11, never more than one. So does how many `FULL` rolls back: the
build before this one had 6 for PFS3 on `copperhf.device`. (The disk image was made afresh for this
build too, from the same file systems.)

**SQLite has not been found at fault in any run** (judged on `copperhf.device`, where a lost commit
fails the run; on IDE only consistency is judged). Every database that could be read was consistent.
Every reported commit that went missing, apart from the one `FULL` allows, did so where SQLite was told
that data was on the disk when it was not: by FFS's flush, and for PFS3 and SFS by the ROM's
`scsi.device`, which reports failed writes as done (below).

### FFS

After a cut mid-write, FFS 40 usually leaves its own structures inconsistent. xdftool reports, for
example, a file whose block count does not match its header. The 3.1 validator cannot repair that, and
the volume stays "not validated": readable, but every write is refused. In 9 to 12 of the 13
runs, depending on the driver and setting, the volume did not validate. In 2 to 5 of those the database
could not even be read (a disk I/O error from the file system). Of the 9 runs in all that did validate,
one, on the IDE with `EXTRA`, lacked the last reported commit. An earlier build lost it in 2 of 3: FFS 40's
flush returns before the data is written (`docs/locking.md`, Sync).

This is FFS, not SQLite. Do not keep a database you care about on FFS under 3.1.

### PFS3 and SFS: a flush that says "done" when the disk failed

A small probe makes this visible: write 2 KB, send `ACTION_FLUSH`, close, repeat, with the disk failing
or cut partway through. On the A1200's IDE, PFS3 and SFS both reported the flush done although device
writes made during it had failed.

**The file systems are not at fault: the ROM's `scsi.device` is.** Writing to the device directly
(`upstream/devprobe.c`) shows that a `CMD_WRITE` the drive fails comes back with `io_Error` 0, on the
A1200's IDE with `scsi.device` 40.12 (3.1) and 47.4 (3.2), and on the A3000's SCSI with 40.12. On the
A1200, 37.64 (3.0) gave the same in a run that sent several kinds of request in one boot. The same
holds when the drive has been cut, as in the crash test (40.12 on both machines, 47.4 on the A1200). On
the A3000 the drive's error reaches the driver, since the same failed write sent as `HD_SCSICMD` is
reported, and `CMD_WRITE` discards it. On the A1200's IDE a failed write is reported neither through
`CMD_WRITE` nor through `HD_SCSICMD` (40.12 and 47.4), nor through TD64 or NSD (47.4; 40.12 does not
support them), while a failed read is, so whether the driver discards the error or never checks for it
is not known. A file system using `CMD_WRITE` on these drivers cannot know that a write failed. On a
device that does report the error (Copperline's `copperhf.device`), PFS3 (19.2 and 26.0) and SFS both
stop at the failed write with their own Retry/Cancel requester, and the flush is never reported done.

SQLite trusts the flush. That is all a program can do: its commit is durable only if the flush before
it was. So on these drivers, the transaction being committed at the moment of the cut can be reported
committed and then be missing after the reboot. Under `FULL` that can come on top of the rollback
`FULL` allows, two in all (SFS, above). After the cut the driver goes on reporting writes done without
sending them to the drive (`upstream/scsi-device-write-errors.md`), so a commit started then can be
reported too. The database is still consistent. On `copperhf.device` no such loss happened (Results).

Why the two file systems lose different numbers was not looked into. Not ours to fix, nor the file
systems': see "To report upstream" below.

## What the library does

- **Every sync is `ACTION_FLUSH` to the file system** (`os_sync`). Its reply is checked: a refusal is
  an I/O error, and the commit fails. The exception is FFS before V43 (DosType `DOS\0` to `DOS\7` on
  3.1), whose reply is junk.
- **`synchronous=EXTRA` makes the commit itself durable.** In SQLite's default journal mode, deleting
  the journal is what commits a transaction. With `EXTRA`, SQLite asks for that deletion to be made
  durable, and the library sends the file system holding the journal an `ACTION_FLUSH` after deleting
  it (`os_sync_dir`). With `FULL`, the default, the last transaction can be rolled back after a power
  cut even on a file system that flushes honestly. On `copperhf.device`, `EXTRA` took that from 3 (PFS3)
  and 7 (SFS) of 13 runs to none; behind the ROM's `scsi.device` the losses that remain come from
  writes it reported done that had failed.

For a program that must lose as little as possible: use `PRAGMA synchronous=EXTRA`, and keep the
database on SFS or PFS3, not FFS. Behind the ROM's `scsi.device` none of the three can promise that a
transaction reported committed survives a power cut at that moment; SFS and PFS3 do promise a
consistent database. Behind a driver that reports failed writes they lost none (Results).

Behind the ROM's `scsi.device` every file system tested can lose reported commits, so the cut runs
there cannot tell a write wrongly reported done from the library forgetting to flush, and judge only
consistency. On `copperhf.device`, the default, they can: any lost commit fails the run. Two other
checks cover the library too: on the host, `test_dir_sync` in `test/vfs_test.c` checks that the VFS
asks for the flush under `EXTRA`; on Kickstart, the crash script's control run (the same writer, no
fault, 20 seconds) must commit with none failing, and under `EXTRA` a journal directory that cannot be
locked, or a flush the file system refuses where its reply is believed (`docs/locking.md`, Sync), fails
every commit there. Whether a flush that was sent and not refused reaches the disk is the file system's
answer, which is what the cut runs measure. The counts above, `EXTRA` against `FULL`, agree.

## To report upstream

These are not ours to fix (the project does not patch other people's code). The write-ups, with a
probe and a script that reproduce them, are in `upstream/`:

- **The ROM's `scsi.device` (37.64, 40.12, 47.4):** a failed `CMD_WRITE` is reported as done:
  `upstream/scsi-device-write-errors.md`. This is what made PFS3's and SFS's flushes look dishonest.
- **PFS3 and SFS:** the drafts `upstream/pfs3-flush.md` and `upstream/sfs-flush.md` blamed them; both
  are superseded by the above and not to be filed.
- **FFS 40:** known and long fixed (V43): the flush does not wait, and a cut mid-write can leave a
  volume the validator cannot repair.
