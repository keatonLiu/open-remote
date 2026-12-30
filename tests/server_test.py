#!/usr/bin/env python3
"""Talks to a freshly started server the way the programs do: server_test.py <openremote_server or signal_relay_server.py>"""
import json
import os
import socket
import struct
import subprocess
import sys
import time

BASE = 32115 if sys.argv[1].endswith(".py") else 31115  # both editions can be tested at the same time
SIGNAL, STUN1, STUN2, RELAY = BASE + 1, BASE, BASE + 3, BASE + 2
MAGIC = 0x5555524D
STUN_REQ, STUN_RESP, BIND, BIND_ACK, DATA = 1, 2, 3, 4, 21
WAIT = 0.8  # seconds; 60 outside of this test
failed = False


def check(ok, what):
    global failed
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    failed = failed or not ok


class Client:
    def __init__(self, device_id=None, token="secret", address="127.0.0.1"):
        self.s = socket.create_connection(("127.0.0.1", SIGNAL), timeout=5, source_address=(address, 0))
        self.s.settimeout(3)
        self.f = self.s.makefile("r", encoding="utf-8")
        if device_id:
            self.send(type="register", device_id=device_id, token=token, lan_ips=["10.0.0.1", "fe80::1"], udp_port=5000,
                      pub_ip="1.2.3.4", pub_port=6000, nat_type="cone")
            self.registered = self.read()

    def send(self, **msg):
        self.s.sendall((json.dumps(msg, separators=(",", ":")) + "\n").encode())

    def read(self):
        try:
            line = self.f.readline()
        except OSError:
            return None
        return json.loads(line) if line else None

    def ask(self, **msg):
        self.send(**msg)
        return self.read()

    def vanish(self):  # without a goodbye: a reset instead of an orderly end
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("hh" if sys.platform == "win32" else "ii", 1, 0))
        self.f.close()
        self.s.close()


def status(*ids):
    r = Client().ask(type="query_status", ids=list(ids))
    return r["online"], r["updating"]


def call(viewer, target, token="secret", session="s1"):
    return viewer.ask(type="connect_req", target_id=target, token=token, session_id=session, from_id="viewer \"1\"",
                      from_pub_ip="5.6.7.8", from_pub_port=7000, from_udp_port=7001, from_lan_ips=["10.0.0.2"],
                      from_nat_type="cone", fps=60, bitrate_kbps=20000)


def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(0.4)
    return s


def packet(kind, token, payload, seq=7):
    return struct.pack("<IBBHII", MAGIC, kind, 0, len(payload), token, seq) + payload


def receive(s):
    try:
        data = s.recv(4096)
    except OSError:
        return None, b""
    return data[4], data[16:]


def run():
    host = Client("host")
    check(host.registered == {"type": "registered", "ok": True, "obs_ip": "127.0.0.1", "relay_port": RELAY}, "registering")
    check(Client().ask(type="register", device_id="")["ok"] is False, "no registration without an id")
    check(host.ask(type="ping")["type"] == "pong" and Client().ask(type="ping")["type"] == "pong", "ping")
    check(status("host", "nobody") == (["host"], []), "who is online")

    viewer = Client("viewer")
    check(call(viewer, "nobody")["error"] == "Target device offline", "calling a computer that is offline")
    check(call(viewer, "host", token="wrong")["error"] == "Invalid access password", "calling with a wrong password")
    ack, ring = call(viewer, "host"), host.read()
    check(ack["ok"] and ack["peer_id"] == "host" and ack["peer_lan_ips"] == ["10.0.0.1", "fe80::1"] and ack["peer_udp_port"] == 5000
          and ack["peer_pub_ip"] == "1.2.3.4" and ack["peer_pub_port"] == 6000 and ack["peer_nat_type"] == "cone"
          and ack["relay_port"] == RELAY, "the caller learns where the computer is")
    check(ring["type"] == "incoming_call" and ring["peer_id"] == "viewer \"1\"" and ring["peer_lan_ips"] == ["10.0.0.2"]
          and ring["peer_udp_port"] == 7001 and ring["peer_pub_ip"] == "5.6.7.8" and ring["peer_pub_port"] == 7000
          and ring["fps"] == 60 and ring["bitrate_kbps"] == 20000 and ring["relay_token"] == ack["relay_token"], "and the computer who calls")
    tokens = [ack["relay_token"]] + [call(viewer, "host")["relay_token"] for _ in range(5)]
    steps = [abs(b - a) for a, b in zip(tokens, tokens[1:])]
    check(all(0 < t < 2**31 for t in tokens) and min(steps) > 100, "session numbers cannot be guessed")
    for _ in range(5):
        host.read()

    viewer.send(type="disconnect", target_id="host", session_id="s1", reason="a \"b\"")
    check(host.read() == {"type": "peer_disconnected", "session_id": "s1", "reason": "a \"b\""}, "hanging up")
    host.send(type="update_endpoint", pub_ip="9.9.9.9", pub_port=1, udp_port=2, nat_type="linear_symmetric", lan_ips=["10.0.0.9"])
    host.ask(type="ping")
    ack = call(viewer, "host")
    check((ack["peer_pub_ip"], ack["peer_pub_port"], ack["peer_udp_port"], ack["peer_lan_ips"]) == ("9.9.9.9", 1, 2, ["10.0.0.9"]),
          "a new address")

    ok = True
    for port in (STUN1, STUN2):
        s = udp()
        s.sendto(packet(STUN_REQ, 0, struct.pack("<Q", 4711)), ("127.0.0.1", port))
        kind, data = receive(s)
        ok = ok and kind == STUN_RESP and struct.unpack("<Q4sHH", data)[0::2] == (4711, s.getsockname()[1])
    check(ok, "telling the public address")

    a, b, stranger, to = udp(), udp(), udp(), ("127.0.0.1", RELAY)
    for role, s in enumerate((a, b)):
        s.sendto(packet(BIND, 555, struct.pack("<B3xI", role, MAGIC)), to)
        check(receive(s) == (BIND_ACK, struct.pack("<B3xI", role, MAGIC)), f"relay: side {role} joins")
    a.sendto(packet(DATA, 555, b"from a"), to)
    b.sendto(packet(DATA, 555, b"from b"), to)
    check(receive(b) == (DATA, b"from a") and receive(a) == (DATA, b"from b"), "relay: both directions")
    stranger.sendto(packet(DATA, 555, b"let me in"), to)
    a.sendto(packet(DATA, 556, b"other session"), to)
    a.sendto(b"\x4d", to)
    check(receive(a)[0] is None and receive(b)[0] is None, "relay: nothing from strangers or for other sessions")

    host.send(type="updating")
    host.ask(type="ping")
    host.s.close()
    host.f.close()
    time.sleep(0.2)
    check(status("host") == ([], ["host"]) and call(viewer, "host")["error"] == "Target device updating", "installing an update")
    host = Client("host")
    check(status("host") == (["host"], []), "back after the update")

    # Every address of its own: whatever starts with 127 is this computer
    limited = "次数过多"
    guesser = Client(address="127.0.1.1")
    errors = [call(guesser, "host", token=f"wrong{i}")["error"] for i in range(6)]
    check(errors[:5] == ["Invalid access password"] * 5 and limited in errors[5], "five wrong passwords, then a break")
    check(limited in call(guesser, "host")["error"] and limited in call(Client(address="127.0.1.1"), "host")["error"],
          "during it not even the right one is accepted, nor on a new connection")
    check(call(Client(address="127.0.1.2"), "host")["ok"], "others are not affected")
    host.read()
    time.sleep(WAIT * 1.2)
    check(call(guesser, "host")["ok"], "accepted again after the break")
    host.read()
    again = [call(guesser, "host", token="wrong")["error"] for _ in range(2)]
    time.sleep(WAIT * 1.2)
    check(limited in again[1] and limited in call(guesser, "host")["error"], "the next break is longer")
    for i in range(16):  # with those above far more than 20 for this computer, each from another place
        call(Client(address=f"127.0.2.{i + 1}"), "host", token="guess")
    check(limited in call(Client(address="127.0.3.1"), "host")["error"], "guessing from many places is limited too")
    check(call(Client(address="127.0.1.2"), "host")["ok"], "but it does not lock out who has been here before")
    host.read()

    two = Client("first")
    two.ask(type="register", device_id="second", token="", lan_ips=[], udp_port=1)
    check(status("first", "second") == (["second"], []), "a connection stands for one computer only")

    flood = Client()
    try:
        for _ in range(64):
            flood.s.sendall(b"x" * 65536)
        ended = flood.read() is None and flood.s.recv(1) == b""
    except (ConnectionError, BrokenPipeError):
        ended = True
    except OSError:
        ended = False
    check(ended, "a line without an end does not fill the memory")

    for i in range(40):  # writing to a connection that is just going away must not hurt the server
        gone = Client("gone")
        gone.vanish()
        for _ in range(3):
            viewer.send(type="disconnect", target_id="gone", session_id=str(i))
    check(viewer.ask(type="ping") is not None and status("host") == (["host"], []), "computers that vanish while being written to")


program = os.path.abspath(sys.argv[1])
server = subprocess.Popen(([sys.executable] if program.endswith(".py") else []) + [program, "--first-wait-ms", str(int(WAIT * 1000)), "--signal-port", str(SIGNAL), "--stun1", str(STUN1), "--stun2", str(STUN2),
                           "--relay-port", str(RELAY)], stdout=subprocess.DEVNULL)
try:
    for _ in range(50):
        try:
            socket.create_connection(("127.0.0.1", SIGNAL), timeout=1).close()
            break
        except OSError:
            time.sleep(0.1)
    run()
    check(server.poll() is None, "the server is still running")
except Exception as e:  # noqa: BLE001 - whatever went wrong, the server has to be stopped
    check(False, f"{type(e).__name__}: {e} (line {e.__traceback__.tb_next.tb_lineno if e.__traceback__.tb_next else '?'}, server exit {server.poll()})")
finally:
    server.kill()
    server.wait()
sys.exit(1 if failed else 0)
