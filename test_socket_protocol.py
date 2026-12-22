#!/usr/bin/env python3
"""Automatic test for Part A (socket server). No GUI needed.

    ./socket_server 5099 &          # start the server
    python3 tests/test_socket_protocol.py 5099

Checks: login, broadcast, private message, /users, duplicate / invalid names,
TCP fragmentation (one message split in two sends) and TCP coalescing
(three messages glued in one send), leave notification.
"""
import socket
import sys
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 5000


def connect(name):
    s = socket.create_connection(("127.0.0.1", PORT))
    s.settimeout(2)
    s.sendall(f"NAME {name}\n".encode())
    return s


def read(s):
    time.sleep(0.3)
    try:
        return s.recv(4096).decode().strip().split("\n")
    except socket.timeout:
        return []


passed = 0


def check(title, condition):
    global passed
    print(("PASS  " if condition else "FAIL  ") + title)
    if not condition:
        sys.exit(1)
    passed += 1


alice = connect("alice")
check("login accepted", read(alice)[0] == "OK")
bob = connect("bob")
check("second login accepted", read(bob)[0] == "OK")
read(alice)  # discard "bob joined"

alice.sendall(b"hello everyone\n")
check("broadcast reaches bob", any("alice: hello everyone" in l for l in read(bob)))
check("sender also receives its own message", any("alice: hello everyone" in l for l in read(alice)))

alice.sendall(b"/w bob secret\n")
check("private message reaches bob", any("(private) alice: secret" in l for l in read(bob)))
check("private message echoed to sender", any("(private to bob): secret" in l for l in read(alice)))

bob.sendall(b"/users\n")
check("/users lists both users", any("alice" in l and "bob" in l for l in read(bob)))

check("duplicate name rejected", read(connect("alice"))[0].startswith("ERR"))
check("invalid name rejected", read(connect("bad name!"))[0].startswith("ERR"))

alice.sendall(b"split ")
time.sleep(0.2)
alice.sendall(b"message\n")
check("message split over two TCP sends arrives as ONE line",
      any(l.endswith("alice: split message") for l in read(bob)))

alice.sendall(b"m1\nm2\nm3\n")
lines = [l for l in read(bob) if "alice: m" in l]
check("three messages glued in one TCP send arrive as THREE lines", len(lines) == 3)

bob.sendall(b"/quit\n")
check("others are told when somebody leaves", any("bob left the chat" in l for l in read(alice)))

print(f"\nAll {passed} checks passed")
