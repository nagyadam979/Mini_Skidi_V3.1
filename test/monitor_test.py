"""Monitor protocol and loopback integration tests; no ESP or LAN access."""
import importlib.util
import io
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location("skidi_monitor", Path(__file__).resolve().parents[1] / "monitor.py")
monitor = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(monitor)


def event(seq=1, boot="1234abcd", body="HEARTBEAT ok"):
    return f"SKIDI_DIAG boot={boot} seq={seq} ms=10 {body}\n".encode()


class ProtocolTests(unittest.TestCase):
    def test_strict_envelope(self):
        self.assertEqual(monitor.parse_event(event())[0:3], ("1234abcd", 1, 10))
        for invalid in (b"", event() + b"extra", event()[:-1], event(body="x\ny"), event(seq=2**32), event(boot="123"), event(body="x" * 512), event()[:-2] + b"\xff\n"):
            with self.subTest(invalid=invalid[:80]):
                self.assertIsNone(monitor.parse_event(invalid))

    def test_replay_reordering_and_reset(self):
        history = monitor.History()
        self.assertTrue(history.accept("1234abcd", 1)[0])
        accepted, notices = history.accept("1234abcd", 3)
        self.assertTrue(accepted)
        self.assertIn("sequence gap 2..2", notices[0])
        self.assertIn("filled", history.accept("1234abcd", 2)[1][0])
        self.assertFalse(history.accept("1234abcd", 2)[0])
        self.assertIn("restart", history.accept("5678abcd", 1)[1][0])
        self.assertTrue(history.accept("1234abcd", 4)[0])
        self.assertEqual(history.current, "5678abcd")
        self.assertEqual(history.accept("5678abcd", 2)[1], [])

    def test_sequence_wrap_and_late_pre_wrap_packet(self):
        history = monitor.History()
        history.accept("1234abcd", 0xfffffffe)
        accepted, notices = history.accept("1234abcd", 0)
        self.assertTrue(accepted)
        self.assertIn("4294967295..4294967295", notices[0])
        self.assertTrue(history.accept("1234abcd", 0xffffffff)[0])
        self.assertFalse(history.accept("1234abcd", 0xffffffff)[0])
        self.assertTrue(history.accept("1234abcd", 1)[0])
        self.assertEqual(history.current, "1234abcd")
        self.assertFalse(history.accept("1234abcd", 0xfffffffe)[0])

    def test_memory_bounded_and_old_replay(self):
        history = monitor.History()
        history.accept("1234abcd", 1)
        history.accept("1234abcd", 1000000)
        state = history.boots["1234abcd"]
        self.assertLessEqual(len(state["missing"]), 2047)
        self.assertFalse(history.accept("1234abcd", 1)[0])
        for i in range(20):
            history.accept(f"{i:08x}", 1)
        self.assertEqual(len(history.boots), 8)

    def test_source_and_stale_recovery_sanitization(self):
        log = io.StringIO()
        lines = []
        client = monitor.Monitor("localhost", 3233, "127.0.0.1", log, lines.append)
        client.address = ("127.0.0.1", 3233)
        client.receive(event(), ("127.0.0.1", 99), 1)
        self.assertIsNone(client.last_packet)
        client.check_stale(5, 0)
        client.check_stale(6, 0)
        self.assertEqual(sum("no valid" in line for line in lines), 1)
        raw = event(body="WIFI bad\x1b[31m\x00\u202e")
        client.receive(raw, client.address, 7)
        client.receive(raw, client.address, 8)
        self.assertFalse(client.stale)
        self.assertEqual(sum("DEVICE" in line for line in lines), 1)
        self.assertNotIn("\x1b", log.getvalue())
        self.assertNotIn("\u202e", log.getvalue())
        device = next(line for line in lines if " DEVICE " in line)
        self.assertEqual(json.loads(device.split(" DEVICE ", 1)[1]), raw.decode())
        client.check_stale(13, 0)
        self.assertTrue(client.stale)

    def test_resolution_failure_keeps_ip_and_logs_transitions(self):
        lines = []
        client = monitor.Monitor("name.local", 3233, "127.0.0.1", io.StringIO(), lines.append)
        old = client.address = ("127.0.0.1", 3233)
        with patch.object(socket, "getaddrinfo", side_effect=socket.gaierror("failed")):
            client.resolve()
            client.resolver.join(1)
            client.poll_resolution()
            client.resolve()
            client.resolver.join(1)
            client.poll_resolution()
        self.assertEqual(client.address, old)
        self.assertEqual(sum("resolution failed" in line for line in lines), 1)
        with patch.object(socket, "getaddrinfo", return_value=[(socket.AF_INET, socket.SOCK_DGRAM, 17, "", ("127.0.0.2", 3233))]):
            client.resolve()
            client.resolver.join(1)
            client.poll_resolution()
        self.assertEqual(client.address, ("127.0.0.2", 3233))
        self.assertTrue(any("resolution recovered" in line for line in lines))

    def test_stalled_resolver_does_not_block_duration(self):
        release = threading.Event()

        def blocked(*args):
            release.wait(2)
            raise socket.gaierror("simulated resolver delay")

        client = monitor.Monitor("name.local", 3233, "127.0.0.1", io.StringIO(), lambda line: None)
        try:
            with patch.object(socket, "getaddrinfo", side_effect=blocked):
                started = time.monotonic()
                client.run(0.05)
                self.assertLess(time.monotonic() - started, 0.5)
        finally:
            release.set()
            if client.resolver:
                client.resolver.join(1)

    def test_duration_watch_stop_and_append_over_loopback(self):
        server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        server.bind(("127.0.0.1", 0))
        server.settimeout(12)
        commands = []
        failures = []

        def device():
            try:
                while True:
                    data, peer = server.recvfrom(512)
                    commands.append(data)
                    if data == b"SKIDI_DIAG WATCH\n":
                        server.sendto(event(), peer)
                        server.sendto(event(), peer)
                        server.sendto(event(seq=3), peer)
                        server.sendto(event(seq=2), peer)
                        server.sendto(b"bad", peer)
                    if data == b"SKIDI_DIAG STOP\n":
                        break
            except Exception as error:
                failures.append(error)

        thread = threading.Thread(target=device)
        thread.start()
        try:
            with tempfile.TemporaryDirectory(prefix="skidi-monitor-test-") as tmp:
                path = Path(tmp) / "events.log"
                path.write_text("existing log\n")
                start = time.monotonic()
                result = subprocess.run([sys.executable, str(SPEC.origin), "--host", "127.0.0.1", "--port", str(server.getsockname()[1]), "--bind", "127.0.0.1", "--log", str(path), "--duration", "11.2"], text=True, capture_output=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertLess(time.monotonic() - start, 14)
                output = path.read_text()
                self.assertTrue(output.startswith("existing log\n"))
                self.assertEqual(output.count(" DEVICE "), 3)
                self.assertIn("rejected 1", output)
                self.assertIn("filled a sequence gap", output)
            thread.join(3)
            self.assertFalse(thread.is_alive())
            self.assertFalse(failures)
            self.assertGreaterEqual(commands.count(b"SKIDI_DIAG WATCH\n"), 2)
            self.assertGreaterEqual(commands.count(b"SKIDI_DIAG KEEP\n"), 2)
            self.assertEqual(commands[-1], b"SKIDI_DIAG STOP\n")
        finally:
            server.close()
            thread.join(3)


if __name__ == "__main__":
    unittest.main()
