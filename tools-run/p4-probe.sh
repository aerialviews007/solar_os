#!/bin/bash
# Boot P4 with serial socket wait=on; capture full boot; poke shell at t=60s.
set -uo pipefail
pkill -9 -f "patched-p4/bin/qemu-syste[m]" 2>/dev/null || true
sleep 1
ROOT=${ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
python3 - <<'EOF' &
import socket, time
s = None
for _ in range(60):
    try:
        s = socket.create_connection(('127.0.0.1', 44445), timeout=5); break
    except OSError:
        time.sleep(1)
if s is None:
    print("CLIENT_FAIL"); raise SystemExit(1)
s.settimeout(150)
buf = b''
t0 = time.time(); poked = False
while time.time() - t0 < 140:
    if not poked and time.time() - t0 > 60:
        poked = True
        s.sendall(b'\r\n'); time.sleep(2); s.sendall(b'help\r\n')
    try:
        d = s.recv(4096)
        if not d: break
        buf += d
    except TimeoutError:
        break
open('/tmp/p4-serial-capture.txt', 'wb').write(buf)
print("CAPTURED", len(buf))
EOF
CLIENT=$!
sleep 2
$ROOT/tools-run/run_p4.sh >/dev/null 2>&1 || true
wait $CLIENT
