"""Provision an Asterisk server using only Python's standard library."""

import argparse
from contextlib import closing, contextmanager
import json
import os
from pathlib import Path
import re
import secrets
import sqlite3
import string
import sys
from collections.abc import Iterator


RESOURCES = Path(__file__).parent
SCHEMA_VERSION = 1


def validate_number(number: str) -> str:
    if re.fullmatch(r"[0-9]{4}", number) is None:
        raise ValueError("An extension must contain exactly four ASCII digits.")
    return number


def validate_domain(domain: str) -> str:
    if len(domain) > 253 or not all(
        re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", label)
        for label in domain.split(".")
    ):
        raise ValueError("Use a DNS hostname or IPv4 address, without a scheme or port.")
    return domain


@contextmanager
def database(state: Path) -> Iterator[sqlite3.Connection]:
    path = state.resolve() / "telefon.sqlite3"
    with closing(sqlite3.connect(f"{path.as_uri()}?mode=rw", uri=True, timeout=2)) as connection:
        connection.row_factory = sqlite3.Row
        connection.execute("PRAGMA foreign_keys = ON")
        if connection.execute("PRAGMA user_version").fetchone()[0] != SCHEMA_VERSION:
            raise ValueError("Unsupported database schema; initialize a compatible state directory.")
        yield connection


def initialize(state: Path, domain: str, module_dir: Path) -> None:
    validate_domain(domain)
    state = state.resolve()
    state.mkdir(mode=0o700, parents=True, exist_ok=True)
    if state.stat().st_mode & 0o077:
        raise PermissionError("The state directory must be accessible only to its owner (mode 700).")
    db_path = state / "telefon.sqlite3"
    if db_path.exists():
        raise FileExistsError("This state directory is already initialized; existing data was not changed.")
    write_configuration(state, module_dir, domain)
    with closing(sqlite3.connect(db_path, timeout=2)) as connection, connection:
        connection.execute("PRAGMA journal_mode = WAL")
        connection.executescript((RESOURCES / "schema.sql").read_text())
        connection.execute("INSERT INTO settings VALUES ('domain', ?)", (domain,))
    db_path.chmod(0o600)


def write_configuration(state: Path, module_dir: Path, domain: str) -> None:
    validate_domain(domain)
    state = state.resolve()
    module_dir = module_dir.resolve()
    if any(char in str(state) + str(module_dir) for char in "\r\n;"):
        raise ValueError("State and module paths must not contain newlines or semicolons.")
    for directory in ("etc", "run", "log", "spool"):
        (state / directory).mkdir(mode=0o700, exist_ok=True)
    for template in (RESOURCES / "asterisk").glob("*.conf"):
        text = (template.read_text().replace("@STATE@", str(state))
                .replace("@MODULES@", str(module_dir)).replace("@DOMAIN@", domain))
        (state / "etc" / template.name).write_text(text)


def configure(state: Path, module_dir: Path | None = None, domain: str | None = None) -> None:
    if module_dir is None:
        config = (state / "etc/asterisk.conf").read_text()
        match = re.search(r"(?m)^astmoddir\s*=>\s*(.+)$", config)
        if match is None:
            raise ValueError("Cannot find the module directory; specify --module-dir.")
        module_dir = Path(match.group(1).strip())
    with database(state) as connection, connection:
        if domain is None:
            row = connection.execute("SELECT value FROM settings WHERE key = 'domain'").fetchone()
            if row is None:
                raise ValueError("No server address is stored; specify --domain.")
            domain = row["value"]
        validate_domain(domain)
        connection.execute(
            "UPDATE ps_endpoints SET transport = 'udp', media_encryption = 'no', "
            "media_encryption_optimistic = 'no'"
        )
        connection.execute("DELETE FROM ps_contacts")
        connection.execute("UPDATE settings SET value = ? WHERE key = 'domain'", (domain,))
        write_configuration(state, module_dir, domain)


def validate_name(name: str) -> str:
    name = name.strip()
    if not name or len(name) > 80 or any(ord(char) < 32 for char in name):
        raise ValueError("A display name must contain 1-80 characters without control characters.")
    return name


def rename_extension(state: Path, number: str, name: str) -> None:
    validate_number(number)
    name = validate_name(name)
    with database(state) as connection, connection:
        if connection.execute(
            "UPDATE extensions SET name = ? WHERE number = ?", (name, number)
        ).rowcount != 1:
            raise ValueError(f"Extension {number} does not exist.")


def add_extension(state: Path, number: str, name: str) -> str:
    validate_number(number)
    name = validate_name(name)
    password = "".join(secrets.choice(string.ascii_letters + string.digits) for _ in range(32))
    identity = f"{number}-{secrets.token_hex(8)}"
    with database(state) as connection, connection:
        if connection.execute("SELECT 1 FROM ps_endpoints WHERE id = ?", (number,)).fetchone():
            raise ValueError(f"Extension {number} already exists.")
        connection.execute(
            "INSERT INTO ps_auths (id, username, password) VALUES (?, ?, ?)",
            (identity, number, password),
        )
        connection.execute("INSERT INTO ps_aors (id) VALUES (?)", (number,))
        connection.execute(
            "INSERT INTO ps_endpoints (id, auth, aors, set_var, transport, media_encryption) "
            "VALUES (?, ?, ?, ?, 'udp', 'no')",
            (number, identity, number, f"AUTH_EXTENSION={number}"),
        )
        connection.execute("INSERT INTO extensions VALUES (?, ?)", (number, name))
    return password


def remove_extension(state: Path, number: str) -> None:
    validate_number(number)
    with database(state) as connection, connection:
        row = connection.execute(
            "SELECT auth, aors FROM ps_endpoints WHERE id = ?", (number,)
        ).fetchone()
        if row is None:
            raise ValueError(f"Extension {number} does not exist.")
        connection.execute("DELETE FROM ps_endpoints WHERE id = ?", (number,))
        connection.execute("DELETE FROM ps_auths WHERE id = ?", (row["auth"],))
        connection.execute("DELETE FROM ps_aors WHERE id = ?", (row["aors"],))


def list_extensions(state: Path) -> list[dict[str, str]]:
    with database(state) as connection:
        return [
            {"number": row["number"], "name": row["name"]}
            for row in connection.execute("SELECT number, name FROM extensions ORDER BY number")
        ]


def backup(state: Path, destination: Path) -> None:
    with database(state) as source:
        descriptor = os.open(destination, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        os.close(descriptor)
        target = sqlite3.connect(destination)
        try:
            source.backup(target)
        finally:
            target.close()


def main() -> int:
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state", type=Path, default=RESOURCES / "var")
    commands = parser.add_subparsers(dest="command", required=True)
    init = commands.add_parser("init", help="Create the SQLite database and LAN server configuration")
    init.add_argument("--domain", required=True)
    init.add_argument("--module-dir", type=Path, default=Path("/usr/lib/asterisk/modules"))
    config = commands.add_parser("configure", help="Regenerate LAN configuration; stop Asterisk first")
    config.add_argument("--module-dir", type=Path)
    config.add_argument("--domain", help="Update the advertised server LAN address")
    add = commands.add_parser("add", help="Add an extension and display its new password once")
    add.add_argument("number")
    add.add_argument("--name", required=True)
    remove = commands.add_parser("remove")
    remove.add_argument("number")
    commands.add_parser("list", help="List provisioned extensions, not live registration status")
    save = commands.add_parser("backup")
    save.add_argument("destination", type=Path)
    commands.add_parser("serve", help="Run Asterisk in the foreground using this state directory")
    web = commands.add_parser("web", help="Run local browser administration")
    web.add_argument("--port", type=int, default=8080)
    web.add_argument("--bind", choices=("127.0.0.1", "0.0.0.0"), default="127.0.0.1")
    phonebook = commands.add_parser("phonebook", help="Serve the read-only LAN phonebook")
    phonebook.add_argument("--port", type=int, default=8081)
    args = parser.parse_args()
    try:
        if args.command == "init":
            initialize(args.state, args.domain, args.module_dir)
            print(f"Initialized {args.state.resolve()} for SIP/UDP and unencrypted RTP on the LAN.")
        elif args.command == "configure":
            configure(args.state, args.module_dir, args.domain)
            print("Configured SIP/UDP and unencrypted RTP. Existing extensions and passwords were preserved.")
        elif args.command == "add":
            password = add_extension(args.state, args.number, args.name)
            print(json.dumps({"number": args.number, "password": password}))
        elif args.command == "remove":
            remove_extension(args.state, args.number)
            print(f"Removed {args.number}. Existing answered calls may finish.")
        elif args.command == "list":
            print(json.dumps(list_extensions(args.state), indent=2))
        elif args.command == "backup":
            backup(args.state, args.destination)
            print(f"Backup saved to {args.destination}. It contains credentials; keep it private.")
        elif args.command == "serve":
            config = args.state.resolve() / "etc/asterisk.conf"
            if not config.is_file():
                raise ValueError("Initialize this state directory before starting the server.")
            os.execvp("asterisk", ["asterisk", "-f", "-C", str(config)])
        elif args.command == "web":
            from server.web import serve
            serve(args.state, args.port, args.bind)
        elif args.command == "phonebook":
            from server.phonebook import serve
            serve(args.state, args.port)
    except (OSError, sqlite3.Error, ValueError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
