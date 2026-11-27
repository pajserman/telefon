from http.client import HTTPConnection
from pathlib import Path
import re
import json
import subprocess
import sqlite3
import tempfile
import threading
import unittest
from urllib.parse import urlencode
from unittest.mock import patch

from server.admin import add_extension, database, initialize, list_extensions
from server.web import create_server, phone_states
from server.phonebook import create_server as create_phonebook_server


class PhoneStateTests(unittest.TestCase):
    def test_reads_endpoint_states_including_leading_zero_numbers(self) -> None:
        output = (
            " Endpoint: <Endpoint/CID........> <State.....> <Channels.>\n"
            " Endpoint: 0101            Unavailable   0 of inf\n"
            " Endpoint: 0102/0102       Not in use    0 of inf\n"
            " Endpoint: 0103            Ringing       1 of inf\n"
            " Endpoint: 0104            In use        1 of inf\n"
            "Objects found: 4\n"
        )
        with patch("server.web.subprocess.run", return_value=subprocess.CompletedProcess([], 0, output)):
            self.assertEqual(phone_states(Path("/state")), {
                "0101": "Offline", "0102": "Idle", "0103": "Ringing", "0104": "In call",
            })

    def test_rejects_failed_or_incomplete_queries_instead_of_reporting_offline(self) -> None:
        for output in ("No such command 'pjsip show endpoints'", "Objects found: 1\n",
                       "Endpoint: 0101 Unexpected 0 of inf\nObjects found: 1\n"):
            with self.subTest(output=output), patch(
                "server.web.subprocess.run", return_value=subprocess.CompletedProcess([], 0, output)
            ), self.assertRaises(ValueError):
                phone_states(Path("/state"))
        with patch("server.web.subprocess.run", side_effect=subprocess.TimeoutExpired("asterisk", 3)):
            with self.assertRaises(subprocess.TimeoutExpired):
                phone_states(Path("/state"))

class PhonebookTests(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.state = Path(temporary.name) / "state"
        initialize(self.state, "localhost", Path("/usr/lib/asterisk/modules"))
        self.server = create_phonebook_server(self.state, 0, "127.0.0.1")
        thread = threading.Thread(target=self.server.serve_forever)
        thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)

    def request(self, method: str = "GET", path: str = "/phonebook") -> tuple[int, str]:
        connection = HTTPConnection("127.0.0.1", self.server.server_port, timeout=5)
        try:
            connection.request(method, path)
            response = connection.getresponse()
            return response.status, response.read().decode()
        finally:
            connection.close()

    def test_directory_contains_names_not_credentials_and_stays_fresh(self) -> None:
        from server.admin import rename_extension, remove_extension
        self.assertEqual(self.request(), (200, ""))
        password = add_extension(self.state, "0102", "Second")
        add_extension(self.state, "0101", "Café\x7f\u202e")
        status, body = self.request()
        self.assertEqual(status, 200)
        self.assertEqual(body, "0101\tCafé  \n0102\tSecond\n")
        self.assertNotIn(password, body)
        rename_extension(self.state, "0102", "Updated")
        remove_extension(self.state, "0101")
        self.assertEqual(self.request(), (200, "0102\tUpdated\n"))
        with patch("server.phonebook.list_extensions", side_effect=sqlite3.OperationalError("locked")):
            self.assertEqual(self.request()[0], 500)

    def test_lan_directory_cannot_access_administration_routes(self) -> None:
        for path in ("/", "/status", "/add", "/rename", "/remove"):
            self.assertEqual(self.request(path=path)[0], 404)
        self.assertEqual(self.request("POST", "/add")[0], 501)
        self.assertEqual(list_extensions(self.state), [])


class WebTests(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.state = Path(temporary.name) / "state"
        initialize(self.state, "localhost", Path("/usr/lib/asterisk/modules"))
        status_patch = patch("server.web.phone_states", return_value={})
        self.states = status_patch.start()
        self.addCleanup(status_patch.stop)
        self.server = create_server(self.state, 0)
        thread = threading.Thread(target=self.server.serve_forever)
        thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)
        status, page = self.request("GET", "/")
        self.assertEqual(status, 200)
        match = re.search(r'name="token" value="([^"]+)"', page)
        self.assertIsNotNone(match)
        assert match is not None
        self.token = match.group(1)

    def request(self, method: str, path: str, fields: dict[str, str] | None = None,
                host: str | None = None) -> tuple[int, str]:
        connection = HTTPConnection("127.0.0.1", self.server.server_port, timeout=5)
        headers = {"Content-Type": "application/x-www-form-urlencoded"}
        if host is not None:
            headers["Host"] = host
        try:
            connection.request(method, path, urlencode(fields) if fields else None, headers)
            response = connection.getresponse()
            self.assertEqual(response.getheader("Cache-Control"), "no-store")
            return response.status, response.read().decode()
        finally:
            connection.close()

    def test_create_rename_and_remove_preserve_credentials_until_removal(self) -> None:
        fields = {"token": self.token, "number": "0101", "name": '<script>alert("x")</script>'}
        status, page = self.request("POST", "/add", fields)
        self.assertEqual(status, 200)
        self.assertIn("&lt;script&gt;", page)
        self.assertNotIn('<script>', page)
        with database(self.state) as connection:
            password = connection.execute("SELECT password FROM ps_auths").fetchone()[0]
        self.assertIn(password, page)
        self.assertIn(f'aria-hidden="true">{password}</code>', self.request("GET", "/")[1])
        self.assertIn("Show password", self.request("GET", "/")[1])
        fields["name"] = "Workshop"
        self.assertEqual(self.request("POST", "/rename", fields)[0], 200)
        with database(self.state) as connection:
            self.assertEqual(connection.execute("SELECT password FROM ps_auths").fetchone()[0], password)
        self.assertEqual(list_extensions(self.state), [{"number": "0101", "name": "Workshop"}])
        self.assertEqual(self.request("POST", "/remove", fields)[0], 400)
        fields["confirm"] = "yes"
        self.assertEqual(self.request("POST", "/remove", fields)[0], 200)
        self.assertEqual(list_extensions(self.state), [])

    def test_invalid_and_forged_forms_do_not_change_accounts(self) -> None:
        fields = {"token": "wrong", "number": "0101", "name": "Workshop"}
        # Error responses are produced by the HTTP server, rather than the UI.
        connection = HTTPConnection("127.0.0.1", self.server.server_port, timeout=5)
        try:
            connection.request("POST", "/add", urlencode(fields),
                               {"Content-Type": "application/x-www-form-urlencoded"})
            response = connection.getresponse()
            self.assertEqual(response.status, 403)
            response.read()
        finally:
            connection.close()
        fields.update(token=self.token, number="101")
        self.assertEqual(self.request("POST", "/add", fields)[0], 400)
        self.assertEqual(list_extensions(self.state), [])

    def test_passwords_are_available_only_in_admin_page_not_status_api(self) -> None:
        password = add_extension(self.state, "0101", "Workshop")
        self.states.return_value = {"0101": "Ringing"}
        status, page = self.request("GET", "/")
        self.assertEqual(status, 200)
        self.assertIn('data-phone-state="0101">Ringing', page)
        self.assertIn(f'aria-hidden="true">{password}</code>', page)
        self.assertIn('data-state="Ringing" data-phone-state="0101"', page)
        self.assertIn('aria-expanded="false" aria-controls="password-0101"', page)
        self.assertIn("setTimeout(updateStates,5000)", page)
        status, data = self.request("GET", "/status")
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(data), {"states": {"0101": "Ringing"}, "error": ""})
        self.assertNotIn(password, data)
        self.states.side_effect = subprocess.TimeoutExpired("asterisk", 3)
        status, data = self.request("GET", "/status")
        self.assertEqual(status, 503)
        self.assertTrue(json.loads(data)["error"])
        status, page = self.request("GET", "/")
        self.assertEqual(status, 200)
        self.assertIn('data-phone-state="0101">Unknown', page)
        self.assertIn("Live status unavailable", page)
