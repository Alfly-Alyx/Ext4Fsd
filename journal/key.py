#!/usr/bin/env python3
"""key.py DIR : changes the emulated USB key of the QEMU source in DIR. It never answers
to one command each time the file /tmp/drop exists, until Windows resets it after 20 s.
Without this file, it no longer loses an answer now and then, as the original does."""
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
open(p, 'w').write(s)
