"""Prints the firmware version of the connected MG75 PRO. Read-only."""
import sys
import time

import hid

device = next((d for d in hid.enumerate(0x1CA5, 0x0807) if d["usage_page"] == 0xFFA0), None)
if device is None:
    sys.exit("Keyboard not found.")
h = hid.device()
h.open_path(device["path"])
msg = [0x5C, 2, 0x01, 0, 0xFF, 0xFF]
msg[3] = (53 + msg[0] + msg[1] + msg[2] + msg[-1]) & 0xFF
h.write(bytes([0] + msg + [0] * 58))
end = time.time() + 1
while time.time() < end:
    r = bytes(h.read(64, 50))
    if len(r) > 4 and r[0] == 0x5C and r[2] == 0x81:
        at = r.find(b"App V")
        if at < 0:
            sys.exit(f"Unexpected reply: {r.hex()}")
        print("Keyboard reports:", r[at:].split(b"\0")[0].decode("ascii", "replace")[:16])
        break
else:
    sys.exit("No reply from the keyboard.")
