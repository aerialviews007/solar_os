#!/usr/bin/env python3
"""Reconnecting TCP serial bridge: streams guest UART to stdout; forwards our stdin to the guest."""
import socket, sys, time, select

HOST, PORT = "127.0.0.1", 44444
sock = None
stdin_open = True
while True:
    if sock is None:
        try:
            sock = socket.create_connection((HOST, PORT), timeout=1)
        except OSError:
            time.sleep(0.5)
            continue
    readers = [sock] + ([sys.stdin] if stdin_open else [])
    r, _, _ = select.select(readers, [], [], 0.5)
    try:
        if sock in r:
            data = sock.recv(4096)
            if not data:
                sock.close(); sock = None; continue
            sys.stdout.buffer.write(data); sys.stdout.buffer.flush()
        if stdin_open and sys.stdin in r:
            line = sys.stdin.readline()
            if not line:
                stdin_open = False
            else:
                sock.sendall(line.encode())
    except OSError:
        sock.close(); sock = None
