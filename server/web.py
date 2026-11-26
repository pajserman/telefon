"""Loopback-only browser administration; no third-party dependencies."""

from html import escape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import re
import secrets
import sqlite3
import subprocess
import sys
from urllib.parse import parse_qs

from server.admin import add_extension, database, list_extensions, remove_extension, rename_extension


def phone_states(state: Path) -> dict[str, str]:
    result = subprocess.run(
        ["asterisk", "-C", str(state.resolve() / "etc/asterisk.conf"),
         "-rx", "pjsip show endpoints"],
        capture_output=True, text=True, check=True, timeout=3,
    )
    labels = {
        "Unavailable": "Offline", "Not in use": "Idle", "In use": "In call",
        "Ringing": "Ringing", "Ring+Inuse": "Ringing / in call",
        "Busy": "Busy", "On Hold": "On hold", "Unknown": "Unknown", "Invalid": "Unknown",
    }
    states = {}
    for line in result.stdout.splitlines():
        if not line.strip().startswith("Endpoint:") or "<Endpoint/" in line:
            continue
        match = re.fullmatch(r"\s*Endpoint:\s+([0-9]{4})(?:/\S+)?\s+(.+?)\s+\d+ of \S+\s*", line)
        if match is None or match.group(2) not in labels:
            raise ValueError("Unexpected Asterisk endpoint status output.")
        states[match.group(1)] = labels[match.group(2)]
    count = re.search(r"Objects found:\s*(\d+)", result.stdout)
    if not (count and int(count.group(1)) == len(states)):
        if not (not states and result.stdout.strip() == "No objects found."):
            raise ValueError("Incomplete Asterisk endpoint status output.")
    return states


def create_server(state: Path, port: int = 8080, bind: str = "127.0.0.1") -> ThreadingHTTPServer:
    if not (state / "telefon.sqlite3").is_file():
        raise ValueError("Initialize the server with 'init --domain SERVER_IP' before starting the web interface.")
    list_extensions(state)
    token = secrets.token_urlsafe(32)

    class Handler(BaseHTTPRequestHandler):
        server: ThreadingHTTPServer

        def setup(self) -> None:
            super().setup()
            self.connection.settimeout(10)

        def snapshot(self) -> tuple[dict[str, str], str]:
            try:
                return phone_states(state), ""
            except (OSError, subprocess.SubprocessError, ValueError) as error:
                self.log_error("Live status unavailable: %s", error)
                return {}, "Live status unavailable; check that Asterisk is running."

        def page(self, status: int = 200, message: str = "") -> None:
            rows = []
            states, status_error = self.snapshot()
            with database(state) as connection:
                passwords = {
                    row["id"]: row["password"]
                    for row in connection.execute(
                        "SELECT ps_endpoints.id, ps_auths.password FROM ps_endpoints "
                        "JOIN ps_auths ON ps_auths.id = ps_endpoints.auth"
                    )
                }
            hidden = f'<input type="hidden" name="token" value="{token}">'
            for item in list_extensions(state):
                number = escape(item["number"], quote=True)
                name = escape(item["name"], quote=True)
                password = passwords.get(item["number"])
                password_cell = (
                    '<details><summary>Show password</summary>'
                    f'<code>{escape(password)}</code></details>'
                    if password is not None else "Account credentials unavailable"
                )
                rows.append(
                    f'<tr><td>{number}</td><td data-phone-state="{number}">'
                    f'{escape(states.get(item["number"], "Unknown"))}</td>'
                    '<td><form method="post" action="/rename">'
                    f'{hidden}<input type="hidden" name="number" value="{number}">'
                    f'<input aria-label="Name for {number}" name="name" value="{name}" '
                    'required maxlength="80"><button>Save name</button></form></td>'
                    f'<td>{password_cell}</td>'
                    f'<td><form method="post" action="/remove">{hidden}'
                    f'<input type="hidden" name="number" value="{number}">'
                    '<label><input type="checkbox" name="confirm" value="yes" required>'
                    'Confirm removal</label><button>Remove</button></form></td></tr>'
                )
            content = (
                '<!doctype html><html lang="en"><meta charset="utf-8">'
                '<meta name="viewport" content="width=device-width, initial-scale=1">'
                '<title>Telefon administration</title>'
                '<style>body{font:16px system-ui;max-width:960px;margin:40px auto;padding:16px}'
                'table{width:100%;border-collapse:collapse}td,th{padding:12px;text-align:left}'
                'input,button{font:inherit;padding:8px;margin:4px}pre{white-space:pre-wrap}'
                '</style><main><h1>Telefon administration</h1>'
                '<p>Live phone state updates every 5 seconds. Offline means '
                'unregistered or unreachable; Unknown means status is not available. '
                'Name changes preserve passwords. Removed accounts cannot register again; '
                'existing calls may finish.</p>'
                '<p>Passwords are available here to local administrators. '
                'Use Show password for an account; keep them private.</p>'
                f'<pre role="status">{escape(message)}</pre>'
                f'<p id="live-status-error" role="status">{escape(status_error)}</p>'
                '<table><caption>Phone accounts</caption><thead><tr>'
                '<th>Number</th><th>State</th><th>Name</th><th>Password</th><th>Remove</th>'
                '</tr></thead><tbody>'
                + "".join(rows) +
                '</tbody></table><h2>Add a phone</h2>'
                f'<form method="post" action="/add">{hidden}'
                '<label>Number <input name="number" pattern="[0-9]{4}" '
                'maxlength="4" placeholder="0101" required></label>'
                '<label>Name <input name="name" maxlength="80" required></label>'
                '<button>Add account</button></form>'
                '<p>New passwords appear in the creation response and can also be '
                'revealed in the account table. Keep them private.</p></main>'
                f'<script nonce="{token}">'
                'async function updateStates(){'
                'const cells=document.querySelectorAll("[data-phone-state]");'
                'const notice=document.getElementById("live-status-error");'
                'try{const response=await fetch("/status",{cache:"no-store"});'
                'const data=await response.json();'
                'if(!response.ok)throw new Error(data.error);'
                'cells.forEach(cell=>{cell.textContent=data.states[cell.dataset.phoneState]??"Unknown"});'
                'notice.textContent="";'
                '}catch(error){cells.forEach(cell=>{cell.textContent="Unknown"});'
                'notice.textContent="Live status unavailable; check that Asterisk is running.";'
                '}finally{setTimeout(updateStates,5000)}}'
                'setTimeout(updateStates,5000);</script></html>'
            ).encode()
            self.send_response(status)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(content)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy",
                             "default-src 'none'; style-src 'unsafe-inline'; "
                             f"script-src 'nonce-{token}'; connect-src 'self'; "
                             "form-action 'self'; frame-ancestors 'none'; base-uri 'none'")
            self.end_headers()
            self.wfile.write(content)

        def valid_host(self) -> bool:
            allowed = {f"localhost:{self.server.server_port}",
                       f"127.0.0.1:{self.server.server_port}"}
            if self.headers.get("Host") not in allowed:
                self.send_error(403, "Use localhost or 127.0.0.1.")
                return False
            return True

        def do_GET(self) -> None:
            if not self.valid_host():
                return
            if self.path not in ("/", "/status"):
                self.send_error(404)
                return
            try:
                if self.path == "/status":
                    states, error = self.snapshot()
                    data = json.dumps({"states": states, "error": error}).encode()
                    self.send_response(503 if error else 200)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Cache-Control", "no-store")
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    self.wfile.write(data)
                else:
                    self.page()
            except (OSError, sqlite3.Error, ValueError) as error:
                self.log_error("Unable to read accounts: %s", error)
                self.send_error(500, "Unable to read accounts; check server logs.")

        def do_POST(self) -> None:
            if not self.valid_host():
                return
            if self.path not in ("/add", "/rename", "/remove"):
                self.send_error(404)
                return
            try:
                length = int(self.headers.get("Content-Length", "0"))
                if not 0 < length <= 4096:
                    raise ValueError("Form must contain 1-4096 bytes.")
                if self.headers.get("Content-Type") != "application/x-www-form-urlencoded":
                    raise ValueError("Expected an HTML form.")
                values = parse_qs(self.rfile.read(length).decode("utf-8"), max_num_fields=8)
                if any(len(value) != 1 for value in values.values()):
                    raise ValueError("Duplicate form fields are not allowed.")
                if not secrets.compare_digest(values.get("token", [""])[0].encode(), token.encode()):
                    self.send_error(403, "Invalid form token; reload the page.")
                    return
                number = values.get("number", [""])[0]
                name = values.get("name", [""])[0]
                if self.path == "/add":
                    password = add_extension(state, number, name)
                    message = f"Created {number}. Save this password now: {password}"
                elif self.path == "/rename":
                    rename_extension(state, number, name)
                    message = f"Updated {number}."
                else:
                    if values.get("confirm") != ["yes"]:
                        raise ValueError("Confirm account removal first.")
                    remove_extension(state, number)
                    message = f"Removed {number}."
                self.page(message=message)
            except (ValueError, UnicodeError, sqlite3.IntegrityError) as error:
                self.log_error("Rejected form: %s", error)
                self.page(400, str(error))
            except (OSError, sqlite3.Error) as error:
                self.log_error("Administration failed: %s", error)
                self.send_error(500, "Administration failed; check server logs.")

    server = ThreadingHTTPServer((bind, port), Handler)
    return server


def serve(state: Path, port: int, bind: str = "127.0.0.1") -> None:
    if not 1 <= port <= 65535:
        raise ValueError("Port must be between 1 and 65535.")
    with create_server(state, port, bind) as server:
        print(f"Telefon administration listening on {bind}:{port}", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            print("Web administration stopped.", file=sys.stderr)
