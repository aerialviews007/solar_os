#!/usr/bin/env python3
"""Connect to a QEMU socket-serial console, capture the boot log, optionally poke
shell commands. QEMU is started with server=on,wait=on, so this client must be
connected before (or immediately after) launch or the guest stays in reset.

usage: serial_capture.py PORT SECONDS [OUT] [POKE_AT] ["cmd1;cmd2"]
"""
import socket, sys, time

port = int(sys.argv[1])
budget = float(sys.argv[2])
out = sys.argv[3] if len(sys.argv) > 3 else "/tmp/serial-capture-%d.txt" % port
poke_at = float(sys.argv[4]) if len(sys.argv) > 4 else 45.0
cmds = (sys.argv[5].split(";") if len(sys.argv) > 5 and sys.argv[5] else ["help"])

s = None
for _ in range(90):
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout=5)
        break
    except OSError:
        time.sleep(1)
if s is None:
    print("CLIENT_FAIL: no listener on %d" % port)
    raise SystemExit(1)

s.settimeout(6)
buf = b""
t0 = time.time()
poked = False
while time.time() - t0 < budget:
    if not poked and time.time() - t0 > poke_at:
        poked = True
        s.sendall(b"\r\n")
        time.sleep(2)
        for c in cmds:
            s.sendall((c.strip() + "\r\n").encode())
            time.sleep(1.5)
    try:
        d = s.recv(4096)
        if not d:
            break
        buf += d
    except socket.timeout:
        continue
    except OSError:
        break
with open(out, "wb") as f:
    f.write(buf)
print("CAPTURED %d bytes -> %s" % (len(buf), out))
