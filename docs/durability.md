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
    WORK=... TARGET=copperhf tools/test-crash-on-amigaos.sh    # the disk on copperhf.device

The disk is on the A1200's IDE, through the ROM's `scsi.device`, unless `TARGET=copperhf` puts it on
Copperline's `copperhf.device` instead: the same disk image, through a driver that reports failed
writes. There a lost commit fails the run; on IDE it is counted as the file system's (`LIARS`).

## Results (Kickstart 3.1, SQLite's default rollback journal)

On the IDE disk, through the ROM's `scsi.device`:

| File system | Database consistent after the cut | Committed transactions kept |
|---|---|---|
| SFS 1.279 | 13 of 13 | the commit in flight at the cut was lost in 0 to 2 of 13 with `EXTRA`, 4 to 5 of 13 with `FULL` |
| PFS3 (pfs3aio) | 13 of 13 | the commit in flight at the cut was lost in 4 to 5 of 13 with `EXTRA`, 7 of 13 with `FULL` |
| FFS 40 (ROM) | when the volume survives | the volume itself is damaged in most runs (below) |

Never more than the one commit in flight was lost. The ranges are over builds of the library: a
change in its code moves where in a commit each cut lands.

The same disk on `copperhf.device`, which reports failed writes (PFS3 19.2, one build of the library):

| File system | Database consistent after the cut | Committed transactions kept, `EXTRA` | `FULL` |
|---|---|---|---|
| SFS 1.279 | 13 of 13 | 13 of 13 | the last commit rolled back in 7 of 13, as `FULL` allows |
| PFS3 (pfs3aio) | 13 of 13 | 13 of 13 | the last commit rolled back in 6 of 13, as `FULL` allows |
| FFS 40 (ROM) | when the volume survives | in every run where it did (5 of 26) | |

With a driver that reports failed writes, `synchronous=EXTRA` on SFS or PFS3 lost no transaction
reported committed. (One SFS run's emulator was killed from outside after its check had passed; it
passed again when rerun.) FFS's volume damage is its own and the same on either driver.

**SQLite has not been found at fault in any run.** Every database that could be read was consistent.
Every loss happened where SQLite was told that data was on the disk when it was not: by FFS's flush, and
for PFS3 and SFS by the ROM's `scsi.device`, which reports failed writes as done (below).

### FFS

After a cut mid-write, FFS 40 usually leaves its own structures inconsistent. xdftool reports, for
example, a file whose block count does not match its header. The 3.1 validator cannot repair that, and
the volume stays "not validated": readable, but every write is refused. In 10 of 13 runs the volume
did not validate. In 4 to 6 of those the database could not even be read (a disk I/O error from the file
system). In the 3 that did validate, one database was complete and two lacked the last commit:
FFS 40's flush returns before the data is written (`docs/locking.md`, Sync).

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

SQLite trusts the flush. That is all a program can do: its commit is durable only if the flush
before it was. So on these drivers, the transaction being committed at the moment of the cut can be
reported committed and then be missing after the reboot. The database is still consistent, and only
that one transaction is lost. Whether it is lost depends on where in the commit the cut lands, which is
why the counts vary between runs of different builds. On `copperhf.device`, which reports them, no such
loss happened (the tables above).

Why PFS3 lost more of these than SFS was not looked into. Not ours to fix, nor the file systems': see
"To report upstream" below.

## What the library does

- **Every sync is `ACTION_FLUSH` to the file system** (`os_sync`). Its reply is checked: a refusal is
  an I/O error, and the commit fails. The exception is FFS before V43 (DosType `DOS\0` to `DOS\7` on
  3.1), whose reply is junk.
- **`synchronous=EXTRA` makes the commit itself durable.** In SQLite's default journal mode, deleting
  the journal is what commits a transaction. With `EXTRA`, SQLite asks for that deletion to be made
  durable, and the library sends the file system holding the journal an `ACTION_FLUSH` after deleting
  it (`os_sync_dir`). With `FULL`, the default, the last transaction can be rolled back after a power
  cut even on a file system that flushes honestly. Here `EXTRA` lowered the losses (PFS3 from 7 to 4 or 5
  of 13, SFS from 4 or 5 to 0 to 2); the rest come from writes the device reported done that had failed.

For a program that must lose as little as possible: use `PRAGMA synchronous=EXTRA`, and keep the
database on SFS or PFS3, not FFS. Behind the ROM's `scsi.device` none of the three can promise that a
transaction reported committed survives a power cut at that moment; SFS and PFS3 do promise a
consistent database. Behind a driver that reports failed writes (here `copperhf.device`), SFS and PFS3
with `EXTRA` kept every transaction reported committed.

On IDE, because every file system tested may lose that one commit, the cut runs there cannot tell a
write wrongly reported done from the library forgetting to flush. On `copperhf.device` they can: a
lost commit fails the run, and with `EXTRA` none was lost on SFS or PFS3. Two other checks cover the
library too: on the host, `test_dir_sync` in
`test/vfs_test.c` checks that the VFS asks for the flush under `EXTRA`; on Kickstart, the crash script's
control run (the same writer, no fault, 20 seconds) must commit with none failing, and under `EXTRA` a
journal directory that cannot be locked, or a flush the file system refuses where its reply is believed
(`docs/locking.md`, Sync), fails every commit there. Whether a flush that was sent and not refused
reaches the disk is the file system's answer, which is what the cut runs measure. The counts above,
`EXTRA` against `FULL`, agree.

## To report upstream

These are not ours to fix (the project does not patch other people's code). The write-ups, with a
probe and a script that reproduce them, are in `upstream/`:

- **The ROM's `scsi.device` (37.64, 40.12, 47.4):** a failed `CMD_WRITE` is reported as done:
  `upstream/scsi-device-write-errors.md`. This is what made PFS3's and SFS's flushes look dishonest.
- **PFS3 and SFS:** the drafts `upstream/pfs3-flush.md` and `upstream/sfs-flush.md` blamed them; both
  are superseded by the above and not to be filed.
- **FFS 40:** known and long fixed (V43): the flush does not wait, and a cut mid-write can leave a
  volume the validator cannot repair.
