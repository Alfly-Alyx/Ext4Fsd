#!/usr/bin/env python3
"""key.py DIR : changes the emulated USB key of the QEMU source in DIR. It never answers
to one command each time the file /tmp/drop exists, until Windows resets it after 20 s.
Without this file, it no longer loses an answer now and then, as the original does.
While /tmp/trace exists, the commands are written in /tmp/cmds: start, duration in ms, command, block, length, status, sense."""
import sys
p = sys.argv[1] + '/hw/usb/dev-storage.c'; s = open(p).read()
def one(a, b):
    global s; assert s.count(a) == 1, a; s = s.replace(a, b)
one("""    s->csw.status = req->status != 0;

    if (s->packet) {
""", """    s->csw.status = req->status != 0;

    s->req = NULL;
    if (s->packet && (s->mode == USB_MSDM_CSW ||
        (s->data_len == 0 && s->mode == USB_MSDM_DATAOUT)) &&
        unlink("/tmp/drop") == 0) {
        fprintf(stderr, "DROPPED the answer to command %02x\\n", req->cmd.buf[0]);
        s->mode = USB_MSDM_CSW;
        scsi_req_unref(req);
        return;
    }
    if (s->packet) {
""")
one("""    scsi_req_unref(req);
    s->req = NULL;
}""", """    scsi_req_unref(req);
}""")
one("    trace_usb_msd_cmd_complete(req->status, req->tag);\n", '''    trace_usb_msd_cmd_complete(req->status, req->tag);
    if (access("/tmp/trace", F_OK) == 0) {
        FILE *t = fopen("/tmp/cmds", "a");
        if (t) {
            fprintf(t, "%.6f %.3f %02x %lld %lld %d %02x/%02x\\n", key_start / 1e6, (g_get_real_time() - key_start) / 1e3, req->cmd.buf[0],
                    (long long)req->cmd.lba, (long long)req->cmd.xfer, req->status, req->sense[2], req->sense[12]);
            fclose(t);
        }
    }
''')
one("            s->req = scsi_req_new(", "            key_start = g_get_real_time();\n            s->req = scsi_req_new(")
one("void usb_msd_command_complete(", "static gint64 key_start;\n\nvoid usb_msd_command_complete(")
open(p, 'w').write(s)
