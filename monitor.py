#!/usr/bin/env python3
"""Opt-in UDP diagnostics for Mini Skidi; no motor or TCP console commands."""

import argparse
from collections import OrderedDict
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import queue
import select
import socket
import time
import threading


PORT = 3233
MAX_PACKET = 512
HEADER = re.compile(rb"SKIDI_DIAG boot=([0-9a-fA-F]{8}) seq=([0-9]{1,10}) ms=([0-9]{1,10}) ([^\r\n]+)\n\Z")


def parse_event(data):
    if len(data) > MAX_PACKET:
        return None
    match = HEADER.fullmatch(data)
    if not match:
        return None
    boot, seq, uptime, body = match.groups()
    seq, uptime = int(seq), int(uptime)
    if max(seq, uptime) > 0xffffffff:
        return None
    try:
        raw = data.decode("utf-8")
    except UnicodeDecodeError:
        return None
    return boot.decode().lower(), seq, uptime, raw


class History:
    """Bound replay deduplication, retaining the eight most recently seen boots."""

    def __init__(self):
        self.boots = OrderedDict()
        self.current = None

    def accept(self, boot, seq):
        notices = []
        if boot not in self.boots:
            if self.current is not None:
                notices.append(f"boot changed {self.current} -> {boot}; ESP restart observed")
            self.current = boot
            self.boots[boot] = {"high": seq, "seen": set(), "missing": set()}
            if len(self.boots) > 8:
                self.boots.popitem(last=False)
        state = self.boots[boot]
        high = state["high"]
        # RFC-style serial arithmetic: small forward steps across uint32 wrap
        # stay forward; delayed pre-wrap packets remain in the old window.
        # Ambiguity after >=2**31 missed events requires a new monitor session.
        seq = high + ((seq - (high & 0xffffffff) + 0x80000000) & 0xffffffff) - 0x80000000
        # Discard records older than the bounded replay window, even if unseen.
        if seq in state["seen"] or seq < high - 2047:
            return False, []
        if seq > high:
            if seq > high + 1:
                notices.append(f"boot={boot} sequence gap {(high + 1) & 0xffffffff}..{(seq - 1) & 0xffffffff}; loss or reordering, not proof of reset")
                state["missing"].update(range(max(high + 1, seq - 2047), seq))
            state["high"] = seq
        elif seq in state["missing"]:
            state["missing"].remove(seq)
            notices.append(f"boot={boot} late/replayed seq={seq & 0xffffffff} filled a sequence gap")
        state["seen"].add(seq)
        floor = state["high"] - 2047
        state["seen"] = {value for value in state["seen"] if value >= floor}
        state["missing"] = {value for value in state["missing"] if value >= floor}
        return True, notices


class Monitor:
    def __init__(self, host, port, bind, log, output=None):
        self.host, self.port, self.bind = host, port, bind
        self.log = log
        self.output = output if output is not None else lambda line: print(line, flush=True)
        self.history = History()
        self.address = None
        self.last_packet = None
        self.stale = False
        self.resolve_failed = False
        self.send_failed = False
        self.rejected = 0
        self.resolver = None
        self.resolution = queue.Queue(maxsize=1)

    def emit(self, kind, text):
        # JSON retains every byte of a valid UTF-8 event while escaping terminal
        # control codes (also Unicode controls) in both the file and the terminal.
        stamp = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
        line = f"{stamp} {kind} {json.dumps(text, ensure_ascii=True)}"
        self.log.write(line + "\n")
        self.log.flush()
        self.output(line)

    def resolve(self):
        # A stalled system mDNS resolver must not block KEEP, Ctrl-C or duration.
        # At most one daemon worker and one result can exist at a time.
        if self.resolver is not None:
            return

        def worker():
            try:
                address = socket.getaddrinfo(self.host, self.port, socket.AF_INET, socket.SOCK_DGRAM)[0][4]
                self.resolution.put((address, None))
            except OSError as error:
                self.resolution.put((None, str(error)))

        self.resolver = threading.Thread(target=worker, daemon=True)
        self.resolver.start()

    def poll_resolution(self):
        try:
            address, error = self.resolution.get_nowait()
        except queue.Empty:
            return False
        self.resolver = None
        if error is not None:
            if not self.resolve_failed:
                self.emit("HOST", f"resolution failed: {error}; retaining last known address")
            self.resolve_failed = True
            return False
        if self.resolve_failed:
            self.emit("HOST", "hostname resolution recovered")
        self.resolve_failed = False
        changed = address != self.address
        if changed:
            self.emit("HOST", f"destination {self.address} -> {address}")
            self.address = address
        return changed

    def send(self, sock, command):
        if self.address is None:
            return
        try:
            sock.sendto(f"SKIDI_DIAG {command}\n".encode("ascii"), self.address)
            if self.send_failed:
                self.emit("HOST", "local UDP send recovered; delivery still unconfirmed")
            self.send_failed = False
        except OSError as error:
            if not self.send_failed:
                self.emit("HOST", f"UDP send failed: {error}")
            self.send_failed = True

    def receive(self, data, source, now):
        event = parse_event(data) if source == self.address else None
        if event is None:
            self.rejected += 1
            return
        boot, seq, _uptime, raw = event
        if self.last_packet is None or self.stale:
            self.emit("HOST", "valid ESP diagnostics received; connection observed/recovered")
        self.last_packet, self.stale = now, False
        accepted, notices = self.history.accept(boot, seq)
        for notice in notices:
            self.emit("HOST", notice)
        if accepted:
            self.emit("DEVICE", raw)

    def check_stale(self, now, started):
        reference = self.last_packet if self.last_packet is not None else started
        if not self.stale and now - reference >= 5:
            self.stale = True
            self.emit("HOST", "no valid ESP datagram for >=5s; WiFi loss, reboot, blocked firmware or UDP loss possible")

    def run(self, duration=None):
        started = time.monotonic()
        deadline = None if duration is None else started + duration
        next_watch = next_keep = next_resolve = started
        next_reject = started + 5
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.bind((self.bind, 0))
            sock.setblocking(False)
            self.emit("HOST", f"monitor started; UDP bind={sock.getsockname()}, target={self.host}:{self.port}; log append mode")
            while deadline is None or time.monotonic() < deadline:
                now = time.monotonic()
                if now >= next_resolve:
                    self.resolve()
                    next_resolve = time.monotonic() + 10
                if self.poll_resolution():
                    next_watch = now
                if now >= next_watch:
                    self.send(sock, "WATCH")
                    next_watch = now + 10
                if now >= next_keep:
                    self.send(sock, "KEEP")
                    next_keep = now + 5
                self.check_stale(now, started)
                if now >= next_reject:
                    if self.rejected:
                        self.emit("HOST", f"rejected {self.rejected} malformed, oversized or unexpected-source datagrams")
                        self.rejected = 0
                    next_reject = now + 5
                timeout = 0.2 if deadline is None else max(0, min(0.2, deadline - now))
                ready, _, _ = select.select([sock], [], [], timeout)
                if ready:
                    # Process a bounded batch so a sender cannot starve KEEP/exit.
                    for _ in range(32):
                        try:
                            data, source = sock.recvfrom(MAX_PACKET + 1)
                        except BlockingIOError:
                            break
                        except OSError as error:
                            self.emit("HOST", f"UDP receive failed: {error}")
                            break
                        self.receive(data, source, time.monotonic())
        except KeyboardInterrupt:
            self.emit("HOST", "Ctrl-C received")
        finally:
            self.send(sock, "STOP")
            sock.close()
            if self.rejected:
                self.emit("HOST", f"rejected {self.rejected} malformed, oversized or unexpected-source datagrams")
            self.emit("HOST", "monitor stopped; STOP sent if address known, delivery unconfirmed; device lease expires after 30s without renewal")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="mini-skidi-v31.local")
    parser.add_argument("--port", type=int, default=PORT)
    parser.add_argument("--bind", default="0.0.0.0", help="local IPv4 interface address, default all interfaces")
    parser.add_argument("--log", type=Path, required=True, help="append UTF-8 JSON-escaped event lines to this file")
    parser.add_argument("--duration", type=float, help="stop after this many seconds (default until Ctrl-C)")
    args = parser.parse_args(argv)
    if not 1 <= args.port <= 65535 or (args.duration is not None and not 0 < args.duration < float("inf")):
        parser.error("port must be 1..65535; duration must be finite and positive")
    try:
        with args.log.open("a", encoding="utf-8") as log:
            Monitor(args.host, args.port, args.bind, log).run(args.duration)
    except OSError as error:
        parser.exit(1, f"monitor: {error}\n")


if __name__ == "__main__":
    main()
