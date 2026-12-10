/* Does a write that the disk fails reach the caller of the device as an error? Sends one kind of request,
** three times, to one block (LBA 64), and logs what the device returned:
**   devprobe query        NSCMD_DEVICEQUERY: the device's type and the commands it says it supports
**   devprobe write        CMD_WRITE           io_Error
**   devprobe write64      TD_WRITE64          io_Error (TD64)
**   devprobe nsdwrite64   NSCMD_TD_WRITE64    io_Error (NSD)
**   devprobe scsiwrite    HD_SCSICMD WRITE10  io_Error, scsi_Status and the sense key
**   devprobe read         CMD_READ            io_Error
** One kind per run, so that the drive's own counts (Copperline's disk.fault.stats) show whether these
** requests reached it. The buffer is longword aligned, from AllocMem(MEMF_PUBLIC), so a DMA driver takes
** its usual path. Run with upstream/run-devprobe.sh on a disk with nothing mounted, with its block
** failing; without the fault, every line should read 0. The device name is the second argument
** (default scsi.device). */
#include <stdio.h>
#include <string.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <exec/errors.h>
#include <devices/trackdisk.h>
#include <devices/scsidisk.h>
#include <devices/newstyle.h>
#include <proto/exec.h>

#define LBA 64                                   /* well inside a blank disk */
#define CDB_LEN 10                               /* WRITE(10) */
#define SENSE_LEN 18
#define CDB_OFF 512                              /* after the block, in the same AllocMem buffer */
#define SENSE_OFF (CDB_OFF + ((CDB_LEN + 3) & ~3)) /* longword aligned */
#define BUFSIZE (SENSE_OFF + ((SENSE_LEN + 3) & ~3)) /* rounded up: a driver may move sense data a longword at a time */

static void io(FILE *log, struct IOStdReq *r, UBYTE *buf, const char *name, UWORD cmd)
{
  int k;
  for(k=0; k<3; k++){
    if( cmd!=CMD_READ ) memset(buf, 0x55+k, 512);
    r->io_Command = cmd;
    r->io_Data = buf;
    r->io_Length = 512;
    r->io_Offset = LBA * 512;                    /* the low 32 bits; io_Actual holds the high ones for TD64 */
    r->io_Actual = 0;
    DoIO((struct IORequest *)r);
    fprintf(log, "%-18s try %d: io_Error %d io_Actual %lu\n", name, k, (int)r->io_Error, (unsigned long)r->io_Actual);
    fflush(log);
  }
}

static void scsi(FILE *log, struct IOStdReq *r, UBYTE *buf)
{
  struct SCSICmd sc;
  UBYTE *cdb = buf + CDB_OFF, *sense = buf + SENSE_OFF;
  int k, at;
  for(k=0; k<3; k++){
    memset(buf, 0x66+k, 512);
    memset(cdb, 0, CDB_LEN);
    memset(sense, 0, SENSE_LEN);
    cdb[0] = 0x2a;                               /* WRITE(10) */
    cdb[5] = LBA;
    cdb[8] = 1;                                  /* one block */
    memset(&sc, 0, sizeof sc);
    sc.scsi_Data = (UWORD *)buf;
    sc.scsi_Length = 512;
    sc.scsi_Command = cdb;
    sc.scsi_CmdLength = CDB_LEN;
    sc.scsi_Flags = SCSIF_WRITE | SCSIF_AUTOSENSE;
    sc.scsi_SenseData = sense;
    sc.scsi_SenseLength = SENSE_LEN;
    r->io_Command = HD_SCSICMD;
    r->io_Data = &sc;
    r->io_Length = sizeof sc;
    DoIO((struct IORequest *)r);
    fprintf(log, "%-18s try %d: io_Error %d scsi_Status %d ", "HD_SCSICMD write", k, (int)r->io_Error, (int)sc.scsi_Status);
    /* The key is in byte 2 of fixed-format sense (0x70/0x71), byte 1 of descriptor format (0x72/0x73).
    ** Decoded only when the driver wrote that response code (the buffer was zeroed before the try) and
    ** reports having returned the key's byte. */
    at = (sense[0] & 0x7e)==0x70 ? 2 : (sense[0] & 0x7e)==0x72 ? 1 : -1;
    if( at>0 && sc.scsi_SenseActual>at ) fprintf(log, "sense key %d", sense[at] & 15);
    else if( sc.scsi_SenseActual==0 && sense[0]==0 ) fprintf(log, "no sense data");
    else fprintf(log, "sense not decoded (first byte 0x%02x)", sense[0]);
    fprintf(log, " (%u bytes reported)", (unsigned)sc.scsi_SenseActual);
    fprintf(log, " scsi_Actual %lu\n", (unsigned long)sc.scsi_Actual);
    fflush(log);
  }
}

static void query(FILE *log, struct IOStdReq *r, UBYTE *buf)
{
  struct NSDeviceQueryResult *q = (struct NSDeviceQueryResult *)buf;
  memset(buf, 0, 512);
  r->io_Command = NSCMD_DEVICEQUERY;
  r->io_Data = q;
  r->io_Length = sizeof(*q);
  r->io_Actual = 0;
  DoIO((struct IORequest *)r);
  fprintf(log, "NSCMD_DEVICEQUERY        io_Error %d io_Actual %lu", (int)r->io_Error, (unsigned long)r->io_Actual);
  if( r->io_Error==0 && r->io_Actual>=16 && q->nsdqr_DevQueryFormat==0 ){
    UWORD *c = q->nsdqr_SupportedCommands;
    fprintf(log, " type %u subtype %u commands", (unsigned)q->nsdqr_DeviceType, (unsigned)q->nsdqr_DeviceSubType);
    while( c && *c ) fprintf(log, " 0x%x", (unsigned)*c++);
  }
  fprintf(log, "\n");
}

int main(int argc, char **argv)
{
  const char *what = argc>1 ? argv[1] : "write";
  const char *dev = argc>2 ? argv[2] : "scsi.device";
  struct MsgPort *port = 0;
  struct IOStdReq *r = 0;
  UBYTE *buf = 0;
  FILE *log;
  int rc = 20;
  if( !(log = fopen("RunProg:probe.log", "w")) ) return 20;
  if( !(port = CreateMsgPort()) || !(r = (struct IOStdReq *)CreateIORequest(port, sizeof(*r)))
   || !(buf = (UBYTE *)AllocMem(BUFSIZE, MEMF_PUBLIC)) ){
    fprintf(log, "out of memory\n");
  }else if( OpenDevice((STRPTR)dev, 0, (struct IORequest *)r, 0) ){
    fprintf(log, "cannot open %s 0\n", dev);
  }else{
    fprintf(log, "%s version %d.%d, %s\n", dev, r->io_Device->dd_Library.lib_Version, r->io_Device->dd_Library.lib_Revision, what);
    rc = 0;
    if( !strcmp(what, "query") ) query(log, r, buf);
    else if( !strcmp(what, "write") ) io(log, r, buf, "CMD_WRITE", CMD_WRITE);
    else if( !strcmp(what, "write64") ) io(log, r, buf, "TD_WRITE64", TD_WRITE64);
    else if( !strcmp(what, "nsdwrite64") ) io(log, r, buf, "NSCMD_TD_WRITE64", NSCMD_TD_WRITE64);
    else if( !strcmp(what, "scsiwrite") ) scsi(log, r, buf);
    else if( !strcmp(what, "read") ) io(log, r, buf, "CMD_READ", CMD_READ);
    else{ fprintf(log, "unknown request %s\n", what); rc = 10; }
    if( rc==0 ) fprintf(log, "done\n");
    CloseDevice((struct IORequest *)r);
  }
  if( buf ) FreeMem(buf, BUFSIZE);
  if( r ) DeleteIORequest((struct IORequest *)r);
  if( port ) DeleteMsgPort(port);
  fclose(log);
  return rc;
}
