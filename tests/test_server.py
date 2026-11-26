import os
import sqlite3
from contextlib import closing
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path

from server.admin import (
    add_extension, backup, configure, database, initialize, list_extensions, remove_extension,
)


class ProvisioningTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.state = Path(self.temporary.name) / "state"
        initialize(self.state, "localhost", Path("/usr/lib/asterisk/modules"))

    def test_leading_zero_identity_and_lan_endpoint(self) -> None:
        password = add_extension(self.state, "0101", "Workshop")
        self.assertGreaterEqual(len(password), 24)
        self.assertEqual(list_extensions(self.state), [{"number": "0101", "name": "Workshop"}])
        with database(self.state) as connection:
            row = connection.execute("SELECT * FROM ps_endpoints").fetchone()
            self.assertEqual(row["id"], "0101")
            self.assertEqual(row["transport"], "udp")
            self.assertEqual(row["media_encryption"], "no")
            self.assertEqual(row["direct_media"], "no")
            self.assertEqual(row["set_var"], "AUTH_EXTENSION=0101")

    def test_reject_invalid_numbers_and_duplicate_without_partial_writes(self) -> None:
        for number in ("101", "01012", "１２３４", "01'1", "0101\n"):
            with self.subTest(number=number), self.assertRaises(ValueError):
                add_extension(self.state, number, "Test")
        add_extension(self.state, "0101", "First")
        with self.assertRaises(ValueError):
            add_extension(self.state, "0101", "Duplicate")
        with database(self.state) as connection:
            for table in ("ps_endpoints", "ps_auths", "ps_aors", "extensions"):
                self.assertEqual(connection.execute(f"SELECT count(*) FROM {table}").fetchone()[0], 1)

    def test_passwords_are_copyable_alphanumeric_and_existing_credentials_are_preserved(self) -> None:
        legacy_password = "existing_password-with-symbols"
        # Force the previous generator's problematic output for a deterministic regression.
        with patch("server.admin.secrets.token_urlsafe", return_value=legacy_password):
            password = add_extension(self.state, "0101", "Workshop")
        self.assertRegex(password, r"\A[A-Za-z0-9]{32}\Z")
        with database(self.state) as connection, connection:
            self.assertEqual(connection.execute("SELECT password FROM ps_auths").fetchone()[0], password)
            connection.execute("UPDATE ps_auths SET password = ?", (legacy_password,))
        configure(self.state)
        with database(self.state) as connection:
            self.assertEqual(
                connection.execute("SELECT password FROM ps_auths").fetchone()[0], legacy_password
            )

    def test_insert_failure_rolls_back_auth_and_aor(self) -> None:
        with database(self.state) as connection, connection:
            connection.execute(
                "CREATE TRIGGER reject_endpoint BEFORE INSERT ON ps_endpoints "
                "BEGIN SELECT RAISE(ABORT, 'test rejection'); END"
            )
        with self.assertRaises(sqlite3.IntegrityError):
            add_extension(self.state, "0101", "Workshop")
        with database(self.state) as connection:
            for table in ("ps_auths", "ps_aors", "extensions"):
                self.assertEqual(connection.execute(f"SELECT count(*) FROM {table}").fetchone()[0], 0)

    def test_removal_and_reassignment_do_not_reuse_contacts_or_credentials(self) -> None:
        old_password = add_extension(self.state, "0101", "First")
        with database(self.state) as connection, connection:
            connection.execute(
                "INSERT INTO ps_contacts (id, uri, expiration_time, endpoint) VALUES (?, ?, ?, ?)",
                ("0101;@old", "sip:0101@old.invalid", 9999999999, "0101"),
            )
        remove_extension(self.state, "0101")
        self.assertEqual(list_extensions(self.state), [])
        with database(self.state) as connection:
            self.assertEqual(connection.execute("SELECT count(*) FROM ps_auths").fetchone()[0], 0)
            self.assertEqual(connection.execute("SELECT count(*) FROM ps_aors").fetchone()[0], 0)
            self.assertEqual(connection.execute("SELECT count(*) FROM ps_contacts").fetchone()[0], 0)
        new_password = add_extension(self.state, "0101", "Replacement")
        self.assertNotEqual(old_password, new_password)
        with self.assertRaises(ValueError):
            remove_extension(self.state, "9999")

    def test_backup_captures_wal_data_and_does_not_overwrite(self) -> None:
        add_extension(self.state, "0101", "Workshop")
        destination = Path(self.temporary.name) / "backup.sqlite3"
        with database(self.state):
            backup(self.state, destination)
        with closing(sqlite3.connect(destination)) as restored:
            self.assertEqual(restored.execute("SELECT number FROM extensions").fetchone()[0], "0101")
        with self.assertRaises(FileExistsError):
            backup(self.state, destination)
        self.assertEqual(destination.stat().st_mode & 0o777, 0o600)

    def test_second_initialization_preserves_data_and_configuration(self) -> None:
        add_extension(self.state, "0101", "Workshop")
        configuration = (self.state / "etc/pjsip.conf").read_bytes()
        with self.assertRaises(FileExistsError):
            initialize(self.state, "other.example", Path("/usr/lib/asterisk/modules"))
        self.assertEqual((self.state / "etc/pjsip.conf").read_bytes(), configuration)
        self.assertEqual(len(list_extensions(self.state)), 1)

    def test_initialization_needs_no_external_tools_or_keys(self) -> None:
        state = Path(self.temporary.name) / "no-tools"
        with patch.dict(os.environ, {"PATH": ""}):
            initialize(state, "localhost", Path("/usr/lib/asterisk/modules"))
        self.assertEqual(list_extensions(state), [])
        self.assertFalse((state / "keys").exists())

    def test_configure_switches_existing_accounts_without_losing_credentials(self) -> None:
        password = add_extension(self.state, "0101", "Workshop")
        with database(self.state) as connection, connection:
            connection.execute("UPDATE ps_endpoints SET transport = 'tls', media_encryption = 'sdes'")
            connection.execute(
                "INSERT INTO ps_contacts (id, uri, expiration_time, endpoint) VALUES (?, ?, ?, ?)",
                ("0101;@old", "sips:0101@old.invalid", 9999999999, "0101"),
            )
        config = self.state / "etc/asterisk.conf"
        config.write_text(config.read_text().replace("/usr/lib/asterisk/modules", "/custom/modules"))
        configure(self.state)
        self.assertEqual(list_extensions(self.state), [{"number": "0101", "name": "Workshop"}])
        self.assertIn("astmoddir => /custom/modules", config.read_text())
        self.assertIn("protocol = udp", (self.state / "etc/pjsip.conf").read_text())
        with database(self.state) as connection:
            row = connection.execute("SELECT transport, media_encryption FROM ps_endpoints").fetchone()
            self.assertEqual(tuple(row), ("udp", "no"))
            self.assertEqual(connection.execute("SELECT password FROM ps_auths").fetchone()[0], password)
            self.assertEqual(connection.execute("SELECT count(*) FROM ps_contacts").fetchone()[0], 0)

    def test_configuration_advertises_server_address_and_can_change_it(self) -> None:
        config = self.state / "etc/pjsip.conf"
        self.assertIn("external_media_address = localhost", config.read_text())
        password = add_extension(self.state, "0101", "Workshop")
        configure(self.state, domain="10.186.43.44")
        text = config.read_text()
        self.assertIn("external_signaling_address = 10.186.43.44", text)
        self.assertIn("external_media_address = 10.186.43.44", text)
        self.assertNotIn("@DOMAIN@", text)
        with database(self.state) as connection:
            self.assertEqual(connection.execute("SELECT value FROM settings WHERE key='domain'").fetchone()[0],
                             "10.186.43.44")
            self.assertEqual(connection.execute("SELECT password FROM ps_auths").fetchone()[0], password)


if __name__ == "__main__":
    unittest.main()
