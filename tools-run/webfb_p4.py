#!/usr/bin/env python3
"""Host-level web mirror of the QEMU display: poll the QEMU monitor's `screendump`,
convert the PPM to PNG, serve it over HTTP with auto-refresh. No guest access needed."""
import http.server, os, socket, struct, subprocess, sys, threading, time, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MON = os.environ.get("SOLAROS_QEMU_MON",
                     os.path.join(ROOT, ".pio", "build", "qemu_esp32p4", "qemu-mon-p4.sock"))
PPM = os.environ.get("SOLAROS_WEBFB_PPM", os.path.join(ROOT, "tools-run", "webfb-p4.ppm"))
PORT = int(os.environ.get("SOLAROS_WEBFB_PORT", "18083"))
STATE = {"png": None, "when": 0.0, "err": ""}

def monitor(cmd, wait=True):
    s = socket.socket(socket.AF_UNIX); s.connect(MON); s.settimeout(4)
    try:
        s.sendall((cmd + "\n").encode())
        if wait:
            try:
                s.recv(4096)
            except socket.timeout:
                pass
    finally:
        s.close()

NAMED = {"\r": "ret", "\n": "ret", " ": "spc", "\t": "tab", "\x7f": "bs",
         "\x08": "bs", "\x1b": "esc", "-": "minus", "=": "equal", ",": "comma",
         ".": "dot", "/": "slash", ";": "semi", "'": "apostrophe", "`": "grave",
         "[": "bracket_left", "]": "bracket_right", "\\": "backslash"}
SHIFTED = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7",
           "*": "8", "(": "9", ")": "0", "+": "equal", "_": "minus", ":": "semi",
           "<": "comma", ">": "dot", "?": "slash", "\"": "apostrophe",
           "{": "bracket_left", "}": "bracket_right", "|": "backslash"}

def sendkey_for(ch):
    if ch in NAMED:
        return NAMED[ch]
    if "a" <= ch <= "z" or "0" <= ch <= "9":
        return ch
    if "A" <= ch <= "Z":
        return "shift-" + ch.lower()
    if ch in SHIFTED:
        return "shift-" + SHIFTED[ch]
    return None

def read_ppm(path):
    with open(path, "rb") as f:
        magic = f.readline().strip()
        if magic != b"P6":
            raise ValueError("not P6 ppm")
        line = f.readline()
        while line.startswith(b"#"):
            line = f.readline()
        w, h = map(int, line.split())
        f.readline()  # maxval
        data = f.read(w * h * 3)
    return w, h, data

def png_bytes(w, h, rgb):
    raw = b"".join(b"\x00" + rgb[i * w * 3:(i + 1) * w * 3] for i in range(h))
    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xffffffff)
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))

def capture_loop():
    n = 0
    while True:
        try:
            subprocess.run(["rm", "-f", PPM], check=True)
            monitor("screendump %s" % PPM)
            for _ in range(10):
                if os.path.exists(PPM):
                    break
                time.sleep(0.2)
            w, h, rgb = read_ppm(PPM)
            STATE["png"] = png_bytes(w, h, rgb)
            STATE["when"] = time.time()
            STATE["err"] = ""
        except Exception as e:
            STATE["err"] = repr(e)
        time.sleep(0.75)

PAGE = """<!doctype html><meta charset=utf-8>
<title>SolarOS QEMU-P4 display</title>
<style>body{background:#111;color:#ccc;font-family:sans-serif;margin:2rem}
img{width:480px;image-rendering:pixelated;border:1px solid #444;background:#000}</style>
<h2>SolarOS QEMU-P4 display (host mirror, auto-refresh)</h2>
<img id=f src=/fb.png><script>
setInterval(()=>{f.src='/fb.png?'+Date.now()},1000);
window.addEventListener('keydown',e=>{
  if(e.ctrlKey||e.metaKey||e.altKey||e.repeat)return;
  let k=e.key; if(k.length!==1&&!['Enter','Backspace','Tab','Escape'].includes(k))return;
  if(k==='Enter')k='\\r'; if(k==='Backspace')k='\\x7f'; if(k==='Tab')k='\\t'; if(k==='Escape')k='\\x1b';
  e.preventDefault();
  fetch('/key',{method:'POST',body:k});
});
</script>
<p>Click the page first, then type &mdash; keys go to the guest display shell via QEMU HID.</p>
<p>%s</p>"""

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, format, *args): pass
    def do_GET(self):
        if self.path.startswith("/fb.png"):
            png = STATE["png"]
            if not png:
                self.send_error(503); return
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(png)))
            self.end_headers(); self.wfile.write(png)
        elif self.path == "/":
            age = "%.1fs ago" % (time.time() - STATE["when"]) if STATE["png"] else "no capture yet"
            body = (PAGE % (age + (" err " + STATE["err"] if STATE["err"] else ""))).encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers(); self.wfile.write(body)
        else:
            self.send_error(404)

    def do_POST(self):
        if self.path != "/key":
            self.send_error(404); return
        n = int(self.headers.get("Content-Length", 0))
        ch = self.rfile.read(n).decode(errors="ignore")[:1]
        key = sendkey_for(ch)
        ok = False
        if key:
            try:
                monitor("sendkey " + key); ok = True
            except Exception:
                pass
        body = b"ok" if ok else b"ignored"
        self.send_response(200 if ok else 400)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers(); self.wfile.write(body)

threading.Thread(target=capture_loop, daemon=True).start()
http.server.ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
