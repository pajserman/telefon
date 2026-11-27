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


PAGE_STYLE = """
:root{font:15px/1.5 system-ui,sans-serif;color:#233047;background:#f3f6fb;
color-scheme:light}
*{box-sizing:border-box}
body{margin:0;padding:40px 24px}
main{max-width:1240px;margin:auto}
h1,h2,p{margin:0 0 12px}
h1{font-size:30px;letter-spacing:-.8px;color:#14213a}
h2{font-size:20px}
.intro{max-width:850px;color:#53627a;margin-bottom:24px}
.eyebrow{font-size:12px;font-weight:700;letter-spacing:1.5px;color:#3458ab;
text-transform:uppercase;margin-bottom:6px}
.panel{background:#fff;border:1px solid #dce3ef;border-radius:16px;
box-shadow:0 4px 20px #14213a08;margin-bottom:24px;overflow:hidden}
.panel-heading{padding:22px 24px;border-bottom:1px solid #e7ecf4}
.panel-heading p,.hint{color:#53627a;font-size:14px}
.panel-heading p{margin:0}
.table-scroll{overflow-x:auto}
table{width:100%;min-width:1120px;table-layout:fixed;border-collapse:collapse}
caption{text-align:left;padding:16px 24px;font-weight:600}
th{font-size:12px;text-transform:uppercase;letter-spacing:.6px;color:#53627a;
background:#f8fafd}
td,th{padding:16px;text-align:left;vertical-align:middle;border-bottom:1px solid #e7ecf4}
tbody tr:last-child td{border-bottom:0}
tbody tr:hover{background:#fafcff}
.number{font:700 16px ui-monospace,monospace;color:#233e77}
.state{display:inline-flex;align-items:center;gap:7px;padding:5px 10px;
border-radius:99px;font-size:12px;font-weight:650;white-space:nowrap;
color:#4b5563;background:#edf0f4}
.state::before{content:"";width:7px;height:7px;border-radius:50%;background:currentColor}
.state[data-state="Idle"]{color:#166534;background:#dcfce7}
.state[data-state="In call"]{color:#1e40af;background:#dbeafe}
.state[data-state="Ringing"],.state[data-state="Ringing / in call"]{
color:#854d0e;background:#fef3c7}
.state[data-state="Busy"]{color:#991b1b;background:#fee2e2}
.state[data-state="On hold"]{color:#6b21a8;background:#f3e8ff}
.state[data-state="Offline"]{color:#475569;background:#e2e8f0}
input,button{font:inherit}
input:not([type=hidden]):not([type=checkbox]){width:100%;min-width:0;padding:9px 11px;
border:1px solid #b9c6da;border-radius:8px;background:#fff;color:#233047}
button{padding:9px 13px;border:1px solid #b9c6da;border-radius:8px;
background:#fff;color:#233e77;font-weight:600;cursor:pointer;white-space:nowrap}
button:hover{background:#edf3ff;border-color:#8a9fc4}
button:active{background:#e0eaff}
button.primary{background:#3159c4;color:#fff;border-color:#3159c4}
button.primary:hover{background:#2648a5}
button.danger{color:#a52626;border-color:#e6bcbc}
button.danger:hover{background:#fff1f1;border-color:#ce8b8b}
input:focus-visible,button:focus-visible{outline:3px solid #85aaff;outline-offset:2px}
.rename-form{display:flex;gap:8px;align-items:center}
.remove-form{display:grid;gap:10px}
.remove-form label{display:flex;gap:8px;align-items:center;font-size:12px;color:#53627a}
input[type=checkbox]{width:16px;height:16px;margin:0;accent-color:#3159c4}
.password{min-width:0}
.password-toggle{font-size:12px;padding:5px 9px}
.password-value{display:block;height:3.8em;margin-top:8px;font:12px/1.6 ui-monospace,monospace;
overflow:auto;overflow-wrap:anywhere;white-space:pre-wrap;visibility:hidden;
padding:6px 8px;border-radius:6px;background:#edf2fa;color:#233047}
.password[data-revealed="true"] .password-value{visibility:visible}
.notice{white-space:pre-wrap;overflow-wrap:anywhere;background:#eaf2ff;color:#233e77;
border:1px solid #c5d7f7;border-radius:10px;padding:14px 18px;margin:0 0 20px}
.notice:empty{display:none}
.notice.error{background:#fff1f1;color:#991b1b;border-color:#efc6c6}
.add-body{padding:24px}
.add-form{display:flex;gap:16px;align-items:end;flex-wrap:wrap;margin-bottom:16px}
.add-form label{display:grid;gap:6px;font-weight:600}
.add-form label:first-of-type{width:130px}
.add-form label:nth-of-type(2){flex:1;min-width:200px}
.add-form button{min-height:42px}
.hint{margin:0}
@media(max-width:600px){body{padding:24px 12px}h1{font-size:26px}
.panel-heading,.add-body{padding:18px}.add-form{gap:12px}
.add-form label:first-of-type,.add-form label:nth-of-type(2){width:100%;flex:auto}
.add-form button{width:100%}}
"""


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
                    '<div class="password" data-revealed="false">'
                    f'<button type="button" class="password-toggle" aria-expanded="false" '
                    f'aria-controls="password-{number}" aria-label="Show password for {number}">'
                    'Show password</button>'
                    f'<code class="password-value" id="password-{number}" aria-hidden="true">'
                    f'{escape(password)}</code></div>'
                    if password is not None else "Account credentials unavailable"
                )
                phone_state = escape(states.get(item["number"], "Unknown"), quote=True)
                rows.append(
                    f'<tr><td class="number">{number}</td><td>'
                    f'<span class="state" data-state="{phone_state}" data-phone-state="{number}">'
                    f'{phone_state}</span></td>'
                    '<td><form class="rename-form" method="post" action="/rename">'
                    f'{hidden}<input type="hidden" name="number" value="{number}">'
                    f'<input aria-label="Name for {number}" name="name" value="{name}" '
                    'required maxlength="80"><button>Save name</button></form></td>'
                    f'<td>{password_cell}</td>'
                    f'<td><form class="remove-form" method="post" action="/remove">{hidden}'
                    f'<input type="hidden" name="number" value="{number}">'
                    '<label><input type="checkbox" name="confirm" value="yes" required>'
                    'Confirm removal</label><button class="danger">Remove</button></form></td></tr>'
                )
            content = (
                '<!doctype html><html lang="en"><meta charset="utf-8">'
                '<meta name="viewport" content="width=device-width, initial-scale=1">'
                '<title>Telefon administration</title>'
                f'<style>{PAGE_STYLE}</style><main><header><p class="eyebrow">Telefon / Local admin</p>'
                '<h1>Telefon administration</h1>'
                '<p class="intro">Manage your phones and see their live state. '
                'State updates every 5 seconds. Offline means '
                'unregistered or unreachable; Unknown means status is not available. '
                'Name changes preserve passwords. Removed accounts cannot register again; '
                'existing calls may finish.</p></header>'
                f'<pre class="notice{" error" if status >= 400 else ""}" role="status">{escape(message)}</pre>'
                f'<p class="notice error" id="live-status-error" role="status">{escape(status_error)}</p>'
                '<section class="panel" aria-labelledby="accounts-heading">'
                '<div class="panel-heading"><h2 id="accounts-heading">Phone accounts</h2>'
                '<p>Passwords are only available to local administrators. Keep them private.</p></div>'
                '<div class="table-scroll" role="region" aria-label="Phone accounts table" tabindex="0">'
                '<table><colgroup><col style="width:8%"><col style="width:16%">'
                '<col style="width:29%"><col style="width:29%"><col style="width:18%"></colgroup>'
                '<caption>Provisioned phones</caption><thead><tr>'
                '<th>Number</th><th>State</th><th>Name</th><th>Password</th><th>Remove</th>'
                '</tr></thead><tbody>'
                + "".join(rows) +
                '</tbody></table></div></section>'
                '<section class="panel" aria-labelledby="add-heading">'
                '<div class="panel-heading"><h2 id="add-heading">Add a phone</h2>'
                '<p>Create an account with a four-digit number and a friendly name.</p></div>'
                '<div class="add-body">'
                f'<form class="add-form" method="post" action="/add">{hidden}'
                '<label>Number <input name="number" pattern="[0-9]{4}" '
                'maxlength="4" placeholder="0101" required></label>'
                '<label>Name <input name="name" maxlength="80" required></label>'
                '<button class="primary">Add account</button></form>'
                '<p class="hint">New passwords appear in the creation response and can also be '
                'revealed in the account table. Keep them private.</p></div></section></main>'
                f'<script nonce="{token}">'
                'document.querySelectorAll(".password-toggle").forEach(button=>{'
                'button.addEventListener("click",()=>{'
                'const reveal=button.getAttribute("aria-expanded")!=="true";'
                'button.setAttribute("aria-expanded",String(reveal));'
                'button.parentElement.dataset.revealed=String(reveal);'
                'document.getElementById(button.getAttribute("aria-controls"))'
                '.setAttribute("aria-hidden",String(!reveal));'
                'button.textContent=reveal?"Hide password":"Show password";'
                'button.setAttribute("aria-label",button.textContent+" for "+'
                'button.getAttribute("aria-controls").replace("password-",""));'
                '});});'
                'function setState(cell,state){cell.textContent=state;cell.dataset.state=state;}'
                'async function updateStates(){'
                'const cells=document.querySelectorAll("[data-phone-state]");'
                'const notice=document.getElementById("live-status-error");'
                'try{const response=await fetch("/status",{cache:"no-store"});'
                'const data=await response.json();'
                'if(!response.ok)throw new Error(data.error);'
                'cells.forEach(cell=>{setState(cell,data.states[cell.dataset.phoneState]??"Unknown")});'
                'notice.textContent="";'
                '}catch(error){cells.forEach(cell=>{setState(cell,"Unknown")});'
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
