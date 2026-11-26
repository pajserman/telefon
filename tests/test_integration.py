"""Opt-in loopback call test; never uses a microphone or speaker."""

from array import array
from collections import deque
from http.server import BaseHTTPRequestHandler
import errno
import math
import os
from pathlib import Path
import queue
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import wave

from server.admin import add_extension, initialize, remove_extension
from server.phonebook import create_server as create_phonebook_server


ROOT = Path(__file__).resolve().parents[1]


class Process:
    def __init__(self, arguments: list[str]) -> None:
        self.process = subprocess.Popen(
            arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, bufsize=1,
        )
        self.events: queue.Queue[str] = queue.Queue()
        self.lines: deque[str] = deque(maxlen=80)
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self) -> None:
        assert self.process.stdout is not None
        for line in self.process.stdout:
            self.lines.append(line.rstrip())
            self.events.put(line)

    def wait_for(self, text: str, timeout: float = 15) -> str:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                line = self.events.get(timeout=0.1)
            except queue.Empty:
                if self.process.poll() is not None:
                    break
                continue
            if text in line:
                return line
        raise AssertionError(f"Did not receive {text!r}:\n" + "\n".join(self.lines))

    def send(self, command: str) -> None:
        assert self.process.stdin is not None
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def close(self) -> None:
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        self.reader.join(timeout=2)
        if self.process.stdin is not None:
            self.process.stdin.close()
        if self.process.stdout is not None:
            self.process.stdout.close()

@unittest.skipUnless((ROOT / "client/build/telefon").is_file(), "build the client with make -C client")
class ClientPhonebookTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.state = Path(self.temporary.name) / "state"
        initialize(self.state, "localhost", Path("/usr/lib/asterisk/modules"))
        try:
            self.server = create_phonebook_server(self.state, 8081, "127.0.0.1")
        except OSError as error:
            if error.errno == errno.EADDRINUSE:
                self.skipTest("TCP 8081 is already in use.")
            raise
        thread = threading.Thread(target=self.server.serve_forever)
        thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)
        secret = Path(self.temporary.name) / "password"
        secret.write_text("test-only-password\n")
        secret.chmod(0o600)
        self.client = Process([
            str(ROOT / "client/build/telefon"), "--server", "127.0.0.1",
            "--number", "0101", "--password-file", str(secret), "--null-audio",
        ])
        self.addCleanup(self.client.close)
        self.client.wait_for("Commands:")

    def test_list_fetches_current_phonebook_with_unicode_and_empty_result(self) -> None:
        from server.admin import rename_extension
        self.client.send("list")
        self.client.wait_for("(no phones provisioned)")
        add_extension(self.state, "0101", "Café workshop")
        add_extension(self.state, "0102", "Second phone")
        self.client.send("list")
        self.client.wait_for("0101\tCafé workshop")
        self.client.wait_for("0102\tSecond phone")
        rename_extension(self.state, "0102", "Updated phone")
        remove_extension(self.state, "0101")
        self.client.send("list")
        self.client.wait_for("0102\tUpdated phone")

    def test_list_reports_errors_and_keeps_processing_commands_during_slow_fetch(self) -> None:
        from unittest.mock import patch
        started = threading.Event()
        release = threading.Event()
        self.addCleanup(release.set)

        def unavailable(state: Path) -> list[dict[str, str]]:
            started.set()
            release.wait(timeout=5)
            raise ValueError("test unavailable")

        with patch("server.phonebook.list_extensions", side_effect=unavailable):
            self.client.send("list")
            self.assertTrue(started.wait(timeout=5))
            self.client.send("hangup")
            self.client.wait_for("no call to hang up", timeout=2)
            self.client.send("list")
            self.client.wait_for("phonebook request is already in progress", timeout=2)
            release.set()
            self.client.wait_for("phonebook server returned HTTP 500")
        self.client.send("list")
        self.client.wait_for("(no phones provisioned)")

    def test_list_rejects_malformed_and_oversized_responses(self) -> None:
        from unittest.mock import patch

        for body, length, message in (
            (b"0101\tbad\x1b[2J\n", 13, "invalid or truncated phonebook response"),
            (b"", 5 * 1024 * 1024, "invalid or oversized phonebook response"),
        ):
            def respond(handler: BaseHTTPRequestHandler) -> None:
                # The server's existing handler supplies the socket and HTTP framing.
                handler.send_response(200)
                handler.send_header("Content-Type", "text/tab-separated-values; charset=utf-8")
                handler.send_header("Content-Length", str(length))
                handler.end_headers()
                handler.wfile.write(body)

            with self.subTest(body=body), patch.object(self.server.RequestHandlerClass, "do_GET", respond):
                self.client.send("list")
                self.client.wait_for(message)
        self.client.send("list")
        self.client.wait_for("(no phones provisioned)")


@unittest.skipUnless((ROOT / "client/build/telefon").is_file(), "build the client with make -C client")
class LanTransportTests(unittest.TestCase):
    def test_client_uses_plain_sip_and_offers_plain_rtp_without_certificates(self) -> None:
        with tempfile.TemporaryDirectory() as directory, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
            try:
                peer.bind(("127.0.0.1", 5060))
            except OSError as error:
                if error.errno == errno.EADDRINUSE:
                    self.skipTest("UDP 5060 is already in use.")
                raise
            peer.settimeout(5)
            secret = Path(directory) / "password"
            secret.write_text("test-only-password\n")
            secret.chmod(0o600)
            client = Process([
                str(ROOT / "client/build/telefon"), "--server", "localhost",
                "--number", "0101", "--password-file", str(secret), "--null-audio",
            ])
            self.addCleanup(client.close)

            def respond(request: str, address: tuple[str, int], status: str) -> None:
                headers = []
                for line in request.split("\r\n")[1:]:
                    name = line.partition(":")[0].lower()
                    if name in ("via", "from", "to", "call-id", "cseq", "contact", "expires"):
                        if name == "to" and ";tag=" not in line:
                            line += ";tag=telefon-test"
                        headers.append(line)
                response = "\r\n".join([f"SIP/2.0 {status}", *headers, "Content-Length: 0", "", ""])
                peer.sendto(response.encode("ascii"), address)

            packet, address = peer.recvfrom(16384)
            registration = packet.decode("ascii")
            self.assertTrue(registration.startswith("REGISTER sip:localhost:5060 SIP/2.0\r\n"))
            self.assertIn("Via: SIP/2.0/UDP ", registration)
            respond(registration, address, "200 OK")
            client.wait_for("registration ready")

            client.send("dial 0102")
            packet, address = peer.recvfrom(16384)
            invitation = packet.decode("ascii")
            self.assertTrue(invitation.startswith("INVITE sip:0102@localhost:5060 SIP/2.0\r\n"))
            self.assertRegex(invitation, r"m=audio [0-9]+ RTP/AVP ")
            self.assertIn("a=rtpmap:0 PCMU/8000", invitation)
            self.assertNotIn("a=crypto:", invitation)
            self.assertNotIn("a=fingerprint:", invitation)
            respond(invitation, address, "486 Busy Here")
            client.wait_for("call ended")
            client.send("quit")
            deadline = time.monotonic() + 10
            peer.settimeout(0.1)
            while client.process.poll() is None and time.monotonic() < deadline:
                try:
                    packet, address = peer.recvfrom(16384)
                except TimeoutError:
                    continue
                if packet.startswith(b"REGISTER "):
                    respond(packet.decode("ascii"), address, "200 OK")
            self.assertEqual(client.process.wait(timeout=2), 0)


@unittest.skipUnless(os.environ.get("TELEFON_INTEGRATION") == "1", "set TELEFON_INTEGRATION=1 to run real calls")
class CallTests(unittest.TestCase):
    def setUp(self) -> None:
        binary = os.environ.get("TELEFON_ASTERISK") or shutil.which("asterisk")
        if binary is None:
            self.fail("Asterisk is missing; install it or set TELEFON_ASTERISK.")
        if not (ROOT / "client/build/telefon").is_file():
            self.fail("Build the client with make -C client first.")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 5060))
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.state = Path(self.temporary.name) / "state"
        modules = Path(os.environ.get("TELEFON_MODULE_DIR", "/usr/lib/asterisk/modules"))
        initialize(self.state, "localhost", modules)
        transport = self.state / "etc/pjsip.conf"
        transport.write_text(transport.read_text().replace("0.0.0.0:5060", "127.0.0.1:5060"))
        self.server = Process([binary, "-f", "-C", str(self.state / "etc/asterisk.conf")])
        self.addCleanup(self.server.close)
        deadline = time.monotonic() + 15
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            probe.settimeout(0.2)
            port = probe.getsockname()[1]
            request = (
                "OPTIONS sip:localhost SIP/2.0\r\n"
                f"Via: SIP/2.0/UDP 127.0.0.1:{port};branch=z9hG4bK-telefon-probe\r\n"
                "Max-Forwards: 70\r\n"
                "From: <sip:probe@localhost>;tag=probe\r\n"
                "To: <sip:localhost>\r\n"
                "Call-ID: telefon-startup-probe\r\n"
                "CSeq: 1 OPTIONS\r\nContent-Length: 0\r\n\r\n"
            ).encode("ascii")
            while True:
                try:
                    probe.sendto(request, ("127.0.0.1", 5060))
                    reply, _ = probe.recvfrom(4096)
                    if reply.startswith(b"SIP/2.0 "):
                        break
                except TimeoutError:
                    pass
                if time.monotonic() > deadline or self.server.process.poll() is not None:
                    self.fail("Asterisk did not start:\n" + "\n".join(self.server.lines))

    def client(self, number: str, password: str, tone: int = 0) -> Process:
        directory = Path(self.temporary.name)
        secret = directory / f"{number}-{time.monotonic_ns()}.secret"
        secret.write_text(password + "\n")
        secret.chmod(0o600)
        arguments = [
            str(ROOT / "client/build/telefon"), "--server", "localhost",
            "--number", number,
            "--password-file", str(secret), "--null-audio",
        ]
        if tone:
            arguments += ["--tone", str(tone), "--record", str(directory / f"{number}.wav")]
        client = Process(arguments)
        self.addCleanup(client.close)
        return client

    def test_calls_audio_and_live_provisioning(self) -> None:
        a = self.client("0101", add_extension(self.state, "0101", "A"), 440)
        b = self.client("0102", add_extension(self.state, "0102", "B"), 660)
        a.wait_for("registration ready")
        b.wait_for("registration ready")

        a.send("dial 9999")
        self.assertIn("code=404", a.wait_for("call ended"))
        add_extension(self.state, "0104", "Offline")
        a.send("dial 0104")
        self.assertIn("code=480", a.wait_for("call ended"))

        a.send("dial 0102")
        b.wait_for("call incoming")
        a.wait_for("call ringing")
        a.send("hangup")
        a.wait_for("call ended")
        b.wait_for("call ended")

        a.send("dial 0102")
        b.wait_for("call incoming")
        b.send("decline")
        declined = a.wait_for("call ended")
        self.assertTrue("code=403" in declined or "code=603" in declined, declined)
        b.wait_for("call ended")

        a.send("dial 0102")
        b.wait_for("call incoming")
        b.send("answer")
        self.assertIn("RTP/PCMU", a.wait_for("media active"))
        self.assertIn("RTP/PCMU", b.wait_for("media active"))
        c = self.client("0103", add_extension(self.state, "0103", "Added during a call"))
        c.wait_for("registration ready")
        c.send("dial 0102")
        self.assertIn("code=486", c.wait_for("call ended"))
        ended_before = [sum("call ended" in line for line in client.lines) for client in (a, b)]
        remove_extension(self.state, "0103")
        time.sleep(1)
        self.assertIsNone(a.process.poll())
        self.assertEqual(
            [sum("call ended" in line for line in client.lines) for client in (a, b)],
            ended_before,
        )
        b.send("hangup")
        a.wait_for("call ended")
        b.wait_for("call ended")
        c.send("dial 0101")
        removed = c.wait_for("call ended")
        self.assertTrue(any(f"code={code}" in removed for code in (401, 403, 404)), removed)

        a.send("dial 0103")
        self.assertIn("code=404", a.wait_for("call ended"))
        new_password = add_extension(self.state, "0103", "Replacement")
        a.send("dial 0103")
        self.assertIn("code=480", a.wait_for("call ended"))
        replacement = self.client("0103", new_password)
        replacement.wait_for("registration ready")

        for client in (a, b):
            client.send("quit")
            self.assertEqual(client.process.wait(timeout=10), 0)
        self.assert_received_tone("0101", 660, 440)
        self.assert_received_tone("0102", 440, 660)

    def assert_received_tone(self, number: str, expected: int, local: int) -> None:
        with wave.open(str(Path(self.temporary.name) / f"{number}.wav")) as recording:
            self.assertEqual((recording.getnchannels(), recording.getsampwidth()), (1, 2))
            rate = recording.getframerate()
            samples = array("h", recording.readframes(recording.getnframes()))
        if sys.byteorder != "little":
            samples.byteswap()
        width = rate // 4

        def score(window: array, frequency: int) -> float:
            energy = sum(sample * sample for sample in window)
            if energy == 0:
                return 0
            real = sum(sample * math.cos(2 * math.pi * frequency * i / rate) for i, sample in enumerate(window))
            imag = sum(sample * math.sin(2 * math.pi * frequency * i / rate) for i, sample in enumerate(window))
            return 2 * (real * real + imag * imag) / (len(window) * energy)

        windows = [samples[start:start + width] for start in range(0, len(samples) - width + 1, width)]
        self.assertTrue(windows, "No audio was recorded.")
        best = max(windows, key=lambda window: score(window, expected))
        self.assertGreater(score(best, expected), 0.7, "Peer tone missing or corrupted.")
        self.assertLess(score(best, local), 0.1, "Local tone leaked into the received audio.")

    def test_rejects_bad_credentials(self) -> None:
        password = add_extension(self.state, "0101", "A")
        bad_password = self.client("0101", "deliberately-wrong")
        bad_password.wait_for("registration unavailable")
        self.assertFalse(any("registration ready" in line for line in bad_password.lines))

        valid = self.client("0101", password)
        valid.wait_for("registration ready")


if __name__ == "__main__":
    unittest.main()
