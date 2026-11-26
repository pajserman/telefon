"""Read-only LAN phonebook. Never exposes credentials or administration routes."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sqlite3
import sys
import unicodedata

from server.admin import list_extensions


def create_server(state: Path, port: int = 8081, bind: str = "0.0.0.0") -> ThreadingHTTPServer:
    if not (state / "telefon.sqlite3").is_file():
        raise ValueError("Initialize the server with 'init --domain SERVER_IP' before starting the phonebook.")
    list_extensions(state)

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self) -> None:
            if self.path != "/phonebook":
                self.send_error(404)
                return
            try:
                rows = []
                for item in list_extensions(state):
                    name = "".join(
                        " " if unicodedata.category(char).startswith("C") else char
                        for char in item["name"]
                    )
                    rows.append(f'{item["number"]}\t{name}\n')
                data = "".join(rows).encode("utf-8")
            except (OSError, sqlite3.Error, ValueError) as error:
                self.log_error("Unable to read phonebook: %s", error)
                self.send_error(500, "Unable to read phonebook; check server logs.")
                return
            self.send_response(200)
            self.send_header("Content-Type", "text/tab-separated-values; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.wfile.write(data)

    return ThreadingHTTPServer((bind, port), Handler)


def serve(state: Path, port: int) -> None:
    if not 1 <= port <= 65535:
        raise ValueError("Port must be between 1 and 65535.")
    with create_server(state, port) as server:
        print(f"Read-only phonebook listening on 0.0.0.0:{port}", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            print("Phonebook stopped.", file=sys.stderr)
