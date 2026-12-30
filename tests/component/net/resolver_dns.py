# SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
"""Run the framework against a private, loopback-only DNS server."""
import argparse
import collections
import os
import re
import signal
import socket
import struct
import subprocess
import threading
import tempfile
import time


def wire_name(name):
    return b"".join(bytes([len(part)]) + part.encode("ascii") for part in name.split(".")) + b"\0"


def record(owner, kind, value):
    return owner + struct.pack("!HHIH", kind, 1, 60, len(value)) + value


class DNS:
    def __init__(self, delay_ms, multi_answers):
        self.multi_answers = multi_answers
        self.delay = delay_ms / 1000
        self.held = []
        self.held_a = threading.Event()
        self.held_ptr = threading.Event()
        self.released = 0
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 0))
        self.queries = collections.Counter()
        self.pending = threading.Event()
        self.first_unanswered_ns = None
        self.thread = threading.Thread(target=self.serve, daemon=True)

    def serve(self):
        while True:
            packet, peer = self.socket.recvfrom(4096)
            offset = 12
            labels = []
            while packet[offset]:
                size = packet[offset]
                labels.append(packet[offset + 1:offset + 1 + size].decode("ascii"))
                offset += size + 1
            name = ".".join(labels).lower()
            kind, = struct.unpack_from("!H", packet, offset + 1)
            question = packet[12:offset + 5]
            self.queries[name, kind] += 1
            if name in {"unanswered.test", "2.0.0.127.in-addr.arpa"}:
                if self.first_unanswered_ns is None:
                    self.first_unanswered_ns = time.monotonic_ns()
                self.pending.set()
                continue
            owner = b"\xc0\x0c"
            answers = []
            exists = name in {"multi.test", "mapped.test", "alias.test", "1.0.0.127.in-addr.arpa"}
            if name == "renamed.test" and kind in (1, 28):
                # The canonical name changes between the native and mapped lookups.
                exists = True
                owner = wire_name("new.test" if kind == 1 else "old.test")
                answers.append(record(b"\xc0\x0c", 5, owner))
                data = socket.inet_aton("127.0.0.1") if kind == 1 else socket.inet_pton(socket.AF_INET6, "::1")
                answers.append(record(owner, kind, data))
            if name == "alias.test":
                for target in ("middle.test", "terminal.test"):
                    answers.append(record(owner, 5, wire_name(target)))
                    owner = wire_name(target)
            if name.endswith(".77.10.in-addr.arpa"):
                continue
            if name in {"refresh.first.test", "refresh.second.test"} and kind == 1:
                answers.append(record(owner, 1, socket.inet_aton("127.0.0.1" if name == "refresh.first.test" else "127.0.0.2")))
                exists = True
            if name in {"multi.test", "mapped.test", "alias.test"} and kind == 1:
                index = min(self.queries[name, kind], len(self.multi_answers)) - 1
                for ip in (self.multi_answers[index] if name == "multi.test" else ("127.0.0.1",)):
                    answers.append(record(owner, kind, socket.inet_pton(socket.AF_INET, ip)))
            if name == "multi.test" and kind == 28:
                for ip in ("::1", "::ffff:127.0.0.1"):
                    answers.append(record(owner, kind, socket.inet_pton(socket.AF_INET6, ip)))
            if name == "1.0.0.127.in-addr.arpa" and kind == 12:
                answers.append(record(owner, kind, wire_name("peer.test")))
            if name in {"barrier.test", "held.test"} and kind == 1:
                answers.append(record(owner, kind, socket.inet_aton("127.0.0.1")))
                exists = True
            if name == "3.0.0.127.in-addr.arpa" and kind == 12:
                answers.append(record(owner, kind, wire_name("released.test")))
                exists = True
            header = packet[:2] + struct.pack("!HHHHH", 0x8180 if exists else 0x8183, 1, len(answers), 0, 0)
            reply = header + question + b"".join(answers)
            if name in {"held.test", "3.0.0.127.in-addr.arpa"}:
                self.held.append((reply, peer))
                event = self.held_a if name == "held.test" else self.held_ptr
                event.set()
            else:
                if name == "barrier.test":
                    for held_reply, held_peer in self.held:
                        self.socket.sendto(held_reply, held_peer)
                        self.released += 1
                    self.held.clear()
                if self.delay:
                    threading.Timer(self.delay, self.socket.sendto, (reply, peer)).start()
                else:
                    self.socket.sendto(reply, peer)


def echo(program, mode, dns, env, measure):
    first = None
    with subprocess.Popen([program, mode, "--config-file=/dev/null"], env=env,
                          stdout=subprocess.PIPE, text=True) as process:
        try:
            for line in process.stdout:
                if line.startswith("PORT "):
                    port = int(line.split()[1])
                    break
            else:
                raise RuntimeError("echo server exited before listening")
            if mode == "ptr":
                first = socket.create_connection(("127.0.0.1", port), timeout=2, source_address=("127.0.0.2", 0))
            if mode != "numeric" and not dns.pending.wait(2):
                raise RuntimeError("expected DNS request never arrived")
            if measure:
                started = time.monotonic_ns()
            with socket.create_connection(("127.0.0.1", port), timeout=2) as client:
                client.sendall(b"x")
                assert client.recv(1) == b"x"
            if measure:
                finished = time.monotonic_ns()
                if mode != "numeric":
                    # First request on a fresh channel has a 900 ms DNS deadline.
                    assert finished - dns.first_unanswered_ns < 900_000_000, "DNS deadline elapsed before echo"
                elapsed = (finished - started) / 1e6
                print(f"{mode} connect through echo: {elapsed:.3f} ms", flush=True)
                assert elapsed <= 100, elapsed
            if first:
                first.sendall(b"y")
                assert first.recv(1) == b"y", "first connection must finish after numeric fallback"
        finally:
            if first:
                first.close()
            process.send_signal(signal.SIGTERM)
            status = process.wait(3)
            assert status == (-signal.SIGTERM & 255), status


def lifetime(program, mode, dns, env):
    with subprocess.Popen([program, mode], env=env, stdout=subprocess.PIPE, text=True) as process:
        peer = None
        try:
            def port(prefix):
                for line in process.stdout:
                    if line.startswith(prefix):
                        return int(line.split()[1])
                raise RuntimeError(f"missing listener {prefix}")

            control_port = port("CONTROL ")
            if mode == "cancel-ptr":
                peer = socket.create_connection(("127.0.0.1", port("TARGET ")), timeout=3,
                                                source_address=("127.0.0.3", 0))
                assert dns.held_ptr.wait(2), "PTR query was not issued"
            else:
                assert dns.held_a.wait(2), "A query was not issued"
            with socket.create_connection(("127.0.0.1", control_port), timeout=3) as control:
                if mode != "shutdown":
                    control.sendall(b"B")
                    assert control.recv(1) == b"B"
                    assert dns.released == 1
                    if peer:
                        assert peer.recv(1) == b"", "pending socket was not closed"
                control.sendall(b"Q")
                assert process.wait(3) == 0
        finally:
            if peer:
                peer.close()
            if process.poll() is None:
                process.kill()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("program")
    parser.add_argument("mode")
    parser.add_argument("--delay-ms", type=int, default=0)
    parser.add_argument("--measure", action="store_true")
    args = parser.parse_args()
    program, mode = args.program, args.mode
    multi_answers = [("127.0.0.2", "127.0.0.1")]
    if mode == "retry":
        multi_answers.append(("127.0.0.3", "127.0.0.1"))
    elif mode == "timer-list4":
        multi_answers = [("127.0.0.2", "127.0.0.3", "127.0.0.1")]
    dns = DNS(args.delay_ms, multi_answers)
    dns.thread.start()
    env = dict(os.environ, SNODEC_TEST_DNS_PORT=str(dns.socket.getsockname()[1]))
    if mode in {"numeric", "a", "ptr"}:
        echo(program, mode, dns, env, args.measure)
    elif mode == "idle-channel":
        with tempfile.NamedTemporaryFile(prefix="resolver-") as config:
            env["SNODEC_TEST_RESOLV_CONF"] = config.name
            subprocess.run([program, mode], env=env, check=True)
        assert dns.queries["refresh.first.test", 1] == dns.queries["refresh.second.test", 1] == 1, dns.queries
    elif mode in {"shutdown", "cancel-flow", "cancel-listen", "cancel-ptr"}:
        lifetime(program, mode, dns, env)
    elif mode == "timer-list4":
        run = subprocess.run([program, mode], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        assert run.returncode == 0, run.stdout
        transitions = re.findall(r"policy-client (connect timeout|connect(?= ')|using next SocketAddress:) '?"
                                 r"multi\.test:\d+ \(([\d.]+):\d+\)", run.stdout)
        first, second, third = multi_answers[0]
        assert transitions == [("connect timeout", first), ("using next SocketAddress:", second),
                               ("connect", second), ("using next SocketAddress:", third)], (transitions, run.stdout)
    else:
        subprocess.run([program, mode], env=env, check=True)
        if mode == "config-list":
            assert dns.queries["multi.test", 1] == 1, dns.queries
        if mode in {"tls-config-error", "tls-transient", "tls-dns-error"}:
            name = "missing.test" if mode == "tls-dns-error" else "mapped.test"
            assert dns.queries[name, 1] > 0, dns.queries
        if mode == "retry":
            assert dns.queries["multi.test", 1] == 2, dns.queries


if __name__ == "__main__":
    main()
