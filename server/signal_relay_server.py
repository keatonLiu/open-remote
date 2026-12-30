#!/usr/bin/env python3
"""
OpenRemote Signaling + STUN/NAT-Detect + UDP Relay Server (Zero-dependency Python 3)
100% protocol-compatible with the C++ server (server/src/main.cpp).
Deploy on Beijing Alibaba Cloud 200Mbps Linux with:
    python3 signal_relay_server.py --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117
"""

import argparse
import asyncio
import json
import math
import secrets
import socket
import struct
import time

PROTO_MAGIC = 0x5555524D
PKT_STUN_REQ = 1
PKT_STUN_RESP = 2
PKT_RELAY_BIND = 3
PKT_RELAY_BIND_ACK = 4
FLAG_VIA_RELAY = 0x01

HDR_FMT = "<IBBHII"
HDR_SIZE = struct.calcsize(HDR_FMT)  # 16 bytes


class DeviceRecord:
    def __init__(self, device_id, token, writer, peer_ip):
        self.device_id = device_id
        self.token = token
        self.writer = writer
        self.obs_ip = peer_ip
        self.lan_ips = []
        self.udp_port = 0
        self.pub_ip = peer_ip
        self.pub_port = 0
        self.nat_type = "unknown"
        self.last_seen = time.time()


class StunProtocol(asyncio.DatagramProtocol):
    def __init__(self, listen_port: int):
        self.listen_port = listen_port
        self.transport = None

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        if len(data) < HDR_SIZE + 8:
            return
        magic, ptype, flags, plen, token, seq = struct.unpack_from(HDR_FMT, data, 0)
        if magic != PROTO_MAGIC or ptype != PKT_STUN_REQ:
            return
        (nonce,) = struct.unpack_from("<Q", data, HDR_SIZE)
        try:
            mapped_ip_bytes = socket.inet_aton(addr[0])
            mapped_ipv4 = struct.unpack("!I", mapped_ip_bytes)[0]
            mapped_ipv4_nbo = struct.unpack("<I", mapped_ip_bytes)[0]
        except OSError:
            return
        payload = struct.pack("<QIHH", nonce, mapped_ipv4_nbo, addr[1], self.listen_port)
        hdr = struct.pack(HDR_FMT, PROTO_MAGIC, PKT_STUN_RESP, 0, len(payload), 0, seq)
        self.transport.sendto(hdr + payload, addr)


class RelayProtocol(asyncio.DatagramProtocol):
    def __init__(self):
        self.transport = None
        # relay_token -> {0: (addr, ts), 1: (addr, ts)}
        self.sessions = {}
        self.bytes_forwarded = 0

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        if len(data) < HDR_SIZE:
            return
        magic, ptype, flags, plen, token, seq = struct.unpack_from(HDR_FMT, data, 0)
        if magic != PROTO_MAGIC or token == 0:
            return

        now = time.time()
        peers = self.sessions.setdefault(token, {})

        if ptype == PKT_RELAY_BIND:
            if len(data) < HDR_SIZE + 8:
                return
            role = data[HDR_SIZE]
            peers[role] = (addr, now)
            ack_payload = struct.pack("<BBBB I", role, 0, 0, 0, PROTO_MAGIC)
            ack = struct.pack(HDR_FMT, PROTO_MAGIC, PKT_RELAY_BIND_ACK, FLAG_VIA_RELAY, len(ack_payload), token, seq)
            self.transport.sendto(ack + ack_payload, addr)
            return

        # Fast-path forwarding: find the other peer bound to this token
        sender_role = None
        for r, (paddr, _) in list(peers.items()):
            if paddr == addr:
                sender_role = r
                peers[r] = (addr, now)
                break

        if sender_role is None:
            return

        other_role = 1 - sender_role
        other = peers.get(other_role)
        if other and (now - other[1] < 60.0):
            self.transport.sendto(data, other[0])
            self.bytes_forwarded += len(data)

    def cleanup_loop(self):
        now = time.time()
        for tok in list(self.sessions.keys()):
            peers = self.sessions[tok]
            for r in list(peers.keys()):
                if now - peers[r][1] > 120.0:
                    del peers[r]
            if not peers:
                del self.sessions[tok]


class PasswordGuard:
    """Keeps passwords from being guessed, see the C++ edition"""

    def __init__(self, first_wait: float):
        self.first_wait = first_wait
        self.by_address = {}  # key -> [wrong ones, time of the last one, blocked until]
        self.by_device = {}
        self.known = set()  # address and device that have been connected with the right password

    def judge(self, address: str, device: str, correct: bool):
        """Whether to accept this attempt, and how long to wait if there were too many wrong ones"""
        now = time.time()
        wait = self.by_address.get(address, (0, 0, 0))[2] - now
        if (address, device) not in self.known:
            wait = max(wait, self.by_device.get(device, (0, 0, 0))[2] - now)
        if wait > 0:
            return False, wait
        if correct:
            if len(self.known) >= 10000:
                self.known.clear()
            self.known.add((address, device))
            return True, 0
        for counters, key, allowed in ((self.by_address, address, 5), (self.by_device, device, 20)):
            if len(counters) >= 10000:
                for k in [k for k, e in counters.items() if now - e[1] > 3 * 3600]:
                    del counters[k]
            wrong, last, until = counters.get(key, (0, now, 0))
            wrong = 1 if now - last > 3 * 3600 else wrong + 1
            if wrong >= allowed:
                until = now + self.first_wait * min(2 ** min(wrong - allowed, 4), 10)
            counters[key] = (wrong, now, until)
        return False, 0


class SignalServer:
    def __init__(self, relay_port: int, first_wait: float):
        self.relay_port = relay_port
        self.passwords = PasswordGuard(first_wait)
        self.devices: dict[str, DeviceRecord] = {}
        self.updating: dict[str, float] = {}  # gone for an update since

    def _alloc_token(self) -> int:
        return 1 + secrets.randbelow(0x7FFFFFFF)  # the two computers know each other by it: nobody may guess it

    def _sign_off(self, dev_id, writer):
        rec = self.devices.get(dev_id)
        if rec and rec.writer is writer:  # or it has connected again meanwhile
            del self.devices[dev_id]
            print(f"[SIGNAL] Unregistered device={dev_id}")

    def _is_updating(self, dev_id: str) -> bool:
        return time.time() - self.updating.get(dev_id, 0) < 300

    async def send_json(self, writer: asyncio.StreamWriter, obj: dict):
        try:
            line = (json.dumps(obj, separators=(",", ":")) + "\n").encode("utf-8")
            writer.write(line)
            await writer.drain()
        except Exception:
            pass

    async def handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
        peer = writer.get_extra_info("peername")
        peer_ip = peer[0] if peer else "127.0.0.1"
        if peer_ip.startswith("::ffff:"):
            peer_ip = peer_ip[7:]
        my_device_id = None
        print(f"[SIGNAL] Client connected: {peer_ip}:{peer[1] if peer else 0}")

        try:
            while True:
                line = await reader.readline()
                if not line:
                    break
                try:
                    msg = json.loads(line.decode("utf-8", errors="ignore").strip())
                except Exception:
                    continue

                mtype = msg.get("type", "")
                if mtype == "ping":
                    if my_device_id and my_device_id in self.devices:
                        self.devices[my_device_id].last_seen = time.time()
                    await self.send_json(writer, {"type": "pong", "ts": int(time.time() * 1000)})

                elif mtype == "register":
                    dev_id = str(msg.get("device_id", "")).strip()
                    if not dev_id:
                        await self.send_json(writer, {"type": "registered", "ok": False, "error": "empty device_id"})
                        continue
                    rec = DeviceRecord(dev_id, str(msg.get("token", "")), writer, peer_ip)
                    rec.lan_ips = msg.get("lan_ips", [])
                    rec.udp_port = int(msg.get("udp_port", 0))
                    rec.pub_ip = str(msg.get("pub_ip", "") or peer_ip)
                    rec.pub_port = int(msg.get("pub_port", 0) or rec.udp_port)
                    rec.nat_type = str(msg.get("nat_type", "unknown"))
                    if my_device_id != dev_id:
                        self._sign_off(my_device_id, writer)
                    self.devices[dev_id] = rec
                    self.updating.pop(dev_id, None)
                    my_device_id = dev_id
                    print(f"[SIGNAL] Registered device={dev_id} pub={rec.pub_ip}:{rec.pub_port} nat={rec.nat_type} lan={rec.lan_ips}")
                    await self.send_json(writer, {
                        "type": "registered",
                        "ok": True,
                        "obs_ip": peer_ip,
                        "relay_port": self.relay_port,
                    })

                elif mtype == "update_endpoint":
                    if my_device_id and my_device_id in self.devices:
                        rec = self.devices[my_device_id]
                        rec.pub_ip = str(msg.get("pub_ip", "") or rec.obs_ip)
                        rec.pub_port = int(msg.get("pub_port", 0))
                        rec.udp_port = int(msg.get("udp_port", rec.udp_port))
                        rec.nat_type = str(msg.get("nat_type", rec.nat_type))
                        if "lan_ips" in msg:
                            rec.lan_ips = msg["lan_ips"]
                        rec.last_seen = time.time()

                elif mtype == "updating":
                    # Sent right before the device goes offline to install a new version
                    if my_device_id:
                        self.updating = {k: v for k, v in self.updating.items() if self._is_updating(k)}
                        self.updating[my_device_id] = time.time()

                elif mtype == "query_status":
                    ids = msg.get("ids", [])
                    ids = [str(i) for i in ids[:200]] if isinstance(ids, list) else []
                    updating = [i for i in ids if self._is_updating(i)]
                    # Clients ping every 10 s; a computer that lost its network never says goodbye
                    online = [i for i in ids if i not in updating and i in self.devices
                              and time.time() - self.devices[i].last_seen < 35]
                    await self.send_json(writer, {"type": "device_status", "online": online, "updating": updating})

                elif mtype == "connect_req":
                    target_id = str(msg.get("target_id", "")).strip()
                    req_token = str(msg.get("token", ""))
                    session_id = str(msg.get("session_id", ""))
                    target = self.devices.get(target_id)
                    if not target:
                        await self.send_json(writer, {
                            "type": "connect_ack", "ok": False, "session_id": session_id,
                            "error": "Target device updating" if self._is_updating(target_id)
                                     else "Target device offline"
                        })
                        continue
                    if target.token:
                        correct = secrets.compare_digest(target.token.encode(), req_token.encode())
                        accepted, wait = self.passwords.judge(peer_ip, target_id, correct)
                        if not accepted:
                            await self.send_json(writer, {
                                "type": "connect_ack", "ok": False, "session_id": session_id,
                                "error": f"密码输错次数过多，请 {math.ceil(wait / 60)} 分钟后再试" if wait > 0
                                         else "Invalid access password"
                            })
                            continue

                    relay_token = self._alloc_token()
                    from_pub_ip = str(msg.get("from_pub_ip", "") or peer_ip)
                    from_pub_port = int(msg.get("from_pub_port", 0))
                    from_lan_ips = msg.get("from_lan_ips", [])
                    from_udp_port = int(msg.get("from_udp_port", 0))
                    from_nat = str(msg.get("from_nat_type", "unknown"))

                    print(f"[SIGNAL] Match session={session_id} {msg.get('from_id')} ({from_pub_ip}:{from_pub_port}/{from_nat}) -> {target_id} ({target.pub_ip}:{target.pub_port}/{target.nat_type}) relay_token={relay_token}")

                    # Notify Host (controlled)
                    await self.send_json(target.writer, {
                        "type": "incoming_call",
                        "session_id": session_id,
                        "peer_id": str(msg.get("from_id", "")),
                        "peer_lan_ips": from_lan_ips,
                        "peer_udp_port": from_udp_port,
                        "peer_pub_ip": from_pub_ip,
                        "peer_pub_port": from_pub_port,
                        "peer_nat_type": from_nat,
                        "relay_token": relay_token,
                        "relay_port": self.relay_port,
                        "fps": int(msg.get("fps", 60)),
                        "bitrate_kbps": int(msg.get("bitrate_kbps", 8000)),
                    })

                    # Ack Viewer (controller)
                    await self.send_json(writer, {
                        "type": "connect_ack",
                        "ok": True,
                        "session_id": session_id,
                        "peer_id": target_id,
                        "peer_lan_ips": target.lan_ips,
                        "peer_udp_port": target.udp_port,
                        "peer_pub_ip": target.pub_ip,
                        "peer_pub_port": target.pub_port,
                        "peer_nat_type": target.nat_type,
                        "relay_token": relay_token,
                        "relay_port": self.relay_port,
                    })

                elif mtype == "disconnect":
                    target_id = str(msg.get("target_id", "")).strip()
                    target = self.devices.get(target_id)
                    if target:
                        ended = {"type": "peer_disconnected", "session_id": str(msg.get("session_id", ""))}
                        if msg.get("reason"):
                            ended["reason"] = str(msg["reason"])
                        await self.send_json(target.writer, ended)
        except Exception as e:
            print(f"[SIGNAL] Client error ({peer_ip}): {e}")
        finally:
            self._sign_off(my_device_id, writer)
            try:
                writer.close()
                await writer.wait_closed()
            except Exception:
                pass


async def main_async(args):
    loop = asyncio.get_running_loop()
    signal_srv = SignalServer(args.relay_port, args.first_wait_ms / 1000)
    tcp_srv = await asyncio.start_server(signal_srv.handle_client, args.bind, args.signal_port)

    t1, _ = await loop.create_datagram_endpoint(lambda: StunProtocol(args.stun1), local_addr=(args.bind, args.stun1))
    t2, _ = await loop.create_datagram_endpoint(lambda: StunProtocol(args.stun2), local_addr=(args.bind, args.stun2))
    tr, relay_proto = await loop.create_datagram_endpoint(RelayProtocol, local_addr=(args.bind, args.relay_port))

    print(f"========================================================")
    print(f" OpenRemote Server Ready (Python3 Portable Edition)")
    print(f"  Signaling TCP : {args.bind}:{args.signal_port}")
    print(f"  STUN UDP #1   : {args.bind}:{args.stun1}")
    print(f"  STUN UDP #2   : {args.bind}:{args.stun2}")
    print(f"  Relay UDP     : {args.bind}:{args.relay_port}")
    print(f"========================================================")

    async def periodic_gc():
        while True:
            await asyncio.sleep(30)
            relay_proto.cleanup_loop()

    gc_task = asyncio.create_task(periodic_gc())
    try:
        async with tcp_srv:
            await tcp_srv.serve_forever()
    finally:
        gc_task.cancel()
        t1.close()
        t2.close()
        tr.close()


if __name__ == "__main__":
    p = argparse.ArgumentParser(description="OpenRemote Signaling + STUN + Relay Server")
    p.add_argument("--bind", default="0.0.0.0")
    p.add_argument("--signal-port", type=int, default=21116)
    p.add_argument("--stun1", type=int, default=21115)
    p.add_argument("--stun2", type=int, default=21118)
    p.add_argument("--relay-port", type=int, default=21117)
    p.add_argument("--first-wait-ms", type=int, default=60000)  # for tests
    asyncio.run(main_async(p.parse_args()))
