# Telefon

A small LAN telephone system: one central server, a browser administration
interface, desktop clients, and an ESP32 test client that call each other using
four-digit numbers.
The project started as a way to bring an old rotary phone back to life.
Real ESP32 audio, the rotary dial, and the hook switch are future work.

## What runs where

| Part | Purpose | Runs on |
| --- | --- | --- |
| Asterisk server | Registers phones, routes calls, and relays audio | Server computer, in Docker |
| SQLite database | Stores phone accounts, credentials, and registrations | Persistent Docker volume |
| Python web interface | Adds/removes accounts, edits names, and shows live phone state | Server computer, in Docker |
| C/PJSIP client | Uses your microphone and speakers to make and receive calls | Each client computer |
| ESP32 test client | Proves calls work over Wi-Fi; audio is mocked | ESP32 DevKit v1 |

Calls use **SIP/UDP and unencrypted RTP audio**. Passwords authenticate phones;
they do not encrypt calls. Use this only on a trusted LAN, not the Internet.
No certificate or SSL setup is needed.

## Before you start

- Use **one server and two client instances** on the same LAN.
- A **Linux server with Docker Engine and Docker Compose** is recommended.
- Docker Engine and Docker Desktop use explicitly published SIP and audio UDP
  ports; host networking is not required.
- The client instructions below target **macOS with Homebrew**. Other Unix-like
  systems need a C compiler, Make, pkg-config, and PJSIP 2.15+ development files
  with audio support.
- Have the project checked out on both server and client computers.
- Run the commands below from the **project root**.

Choose the server computer's LAN IPv4 address. The examples use
**`192.168.1.50`**: replace it everywhere with your actual server IP.
On Linux, `hostname -I` lists addresses; choose the one reachable from your clients.
On macOS, find it in System Settings under Network.

Allow these ports through the server firewall **from your LAN only**:

| Port | Purpose |
| --- | --- |
| UDP 5060 | SIP registration and call signaling |
| UDP 10000-10199 | Call audio |
| TCP 8080, localhost only | Web administration; not exposed to the LAN |

## 1. Set up the server

On the **server computer**, build the two services:

```sh
docker compose build server web
```

Initialize the database and configuration:

```sh
docker compose run --rm server init --domain 192.168.1.50
```

**Run `init` only once.** This starts a temporary setup container, then removes
that container. The database and configuration remain in the persistent volume.
It does not start the telephone server.

Create two phone accounts:

```sh
docker compose run --rm server add 0101 --name "Phone A"
docker compose run --rm server add 0102 --name "Phone B"
```

Each command prints a generated password. **Save the password for each number
privately**; existing passwords cannot be viewed in the web interface.
Numbers must contain exactly four digits, including leading zeros.

Start the telephone server and web interface in the background:

```sh
docker compose up -d server web
```

If your server is already initialized, skip initialization and account creation.
Use the existing accounts; do not delete the volume just to restart.

## 2. Check the server and open the web interface

Check both containers:

```sh
docker compose ps -a
```

Both `server` and `web` should show **Up**. A message saying a container
"Started" does not guarantee that the application stayed running.

Confirm that Asterisk is responding:

```sh
docker compose exec server asterisk -C /var/lib/telefon/etc/asterisk.conf -rx "core show uptime"
```

Open **http://localhost:8080** in a browser **on the server computer**.
You can add accounts, save new display names, and remove accounts after confirming.
Numbers cannot be edited; remove and recreate an account to change its number.
New passwords appear in the creation response, so save them before leaving the page.
Adding or removing accounts does not require a server restart.

The **State** column updates every 5 seconds without clearing unsaved form input:

| State | Meaning |
| --- | --- |
| Offline | Unregistered or unreachable; not necessarily powered off |
| Idle | Available and not in a call |
| Ringing | An incoming call is ringing |
| In call | The phone is in use |
| Busy / On hold | Asterisk reports the phone as busy or on hold |
| Ringing / in call | Asterisk reports simultaneous ringing and call activity |
| Unknown | Live status is unavailable or the endpoint has not been reported |

### Opening the web interface from another computer

The web interface **has no login** and is deliberately restricted to the
server's localhost address. `http://192.168.1.50:8080` will not work from the LAN.

If the server supports SSH, run this on your own computer:

```sh
ssh -N -L 8080:127.0.0.1:8080 user@192.168.1.50
```

Replace `user` with your server's SSH username. Leave that terminal open, then
open **http://localhost:8080** in your browser. Do not publish the
unauthenticated web interface directly to the LAN or Internet.

## 3. Build and connect the clients

On **each client Mac**, install the dependencies and build:

```sh
brew install pjproject pkg-config
make -C client
```

If no compiler is installed, install Apple's command-line tools with
`xcode-select --install`, then retry the build.

On Phone A's computer:

```sh
client/build/telefon --server 192.168.1.50 --number 0101
```

Enter the password generated for **0101** at the hidden prompt.

On Phone B's computer:

```sh
client/build/telefon --server 192.168.1.50 --number 0102
```

Enter **0102**'s password. Wait for both clients to print:

```text
registration ready
```

Allow microphone access if your operating system asks. The client uses the
default microphone and output device. **Two computers with headsets are
recommended**. For an initial test, two terminals on one computer can run
different numbers, but they share audio hardware and may cause feedback.
Use a different number for each client; each number allows one registration.

## 4. Make a call

In Phone A's terminal:

```text
dial 0102
```

When Phone B prints `call incoming`, type in Phone B's terminal:

```text
answer
```

Talk, then type `hangup` in either terminal to end the call.

| Client command | Action |
| --- | --- |
| `dial 0102` | Call another four-digit number |
| `answer` | Accept an incoming call |
| `decline` | Reject an incoming call |
| `hangup` | End the current call |
| `quit` | Close the client |

Each client supports one call at a time.

## 5. Optional: ESP32 test client

[esp32/](./esp32/) contains firmware that turns an **ESP32 DevKit v1** into a
phone controlled from the serial monitor. It uses the same server and commands.
Audio is mocked: during a call it sends a **440 Hz test tone** (heard on the
desktop client) and counts received audio packets instead of playing them.
No microphone, speaker, or DAC wiring is needed.

1. Create an account for the ESP32 in the web interface, for example **0103**,
   and save its password.
2. Copy the settings template and fill in your Wi-Fi, server IP, number, and
   password. Values are compiled into the firmware at flash time:

   ```sh
   cp esp32/telefon_esp32/telefon_config.example.h esp32/telefon_esp32/telefon_config.h
   ```

   `telefon_config.h` is ignored by git; do not commit it. The ESP32 needs
   **2.4 GHz Wi-Fi** on the same LAN as the server.
3. Connect the board by USB, then build, flash, and open the serial monitor with
   [PlatformIO](https://platformio.org/) (`pip install platformio`, or the
   PlatformIO extension for VS Code):

   ```sh
   cd esp32
   pio run --target upload
   pio device monitor
   ```

   Alternatively, open `esp32/telefon_esp32/telefon_esp32.ino` in the Arduino
   IDE, install the **esp32 by Espressif** board package, select
   **ESP32 Dev Module**, upload, and open the Serial Monitor at **115200 baud**
   with line ending set to **Newline**.

After boot, the monitor shows `wifi connected` and then
`registration ready code=200 ready`. Type the same commands as the desktop
client, plus `status` and `help`:

```text
dial 0101
answer
decline
hangup
status
```

During a call it prints `media rtp sent=... received=...` every 5 seconds; both
numbers increasing means audio flows in both directions. `quit` unregisters the
ESP32; press the board's **EN/RESET** button to start again. To change Wi-Fi or
account settings, edit `telefon_config.h` and flash again. Set
`TELEFON_TEST_TONE_HZ` to `0` to send silence instead of a tone.

If no serial port appears, use a USB data cable (not charge-only) and install the
USB-serial driver for your board (commonly CP210x or CH340). If registration
times out, check the server IP and that the server firewall allows UDP 5060 and
10000-10199 from the ESP32's Wi-Fi network.

## Troubleshooting

### A container exits or disappears from `docker compose ps`

```sh
docker compose ps -a
docker compose logs --tail=100 server web
```

If logs say the state is uninitialized, run the `init` step once.
If logs say it is already initialized, keep the existing data and skip `init`.

### The web page does not open

- Use **http://localhost:8080 on the server computer**, or use the SSH tunnel above.
- Check `docker compose ps -a web` and `docker compose logs --tail=100 web`.
- Its port mapping should show `127.0.0.1:8080->8080/tcp`.
- If another application uses port 8080, stop that application or choose another
  port consistently in the Compose web command and port mapping.
- An Unknown state with a live-status error means the web interface cannot
  query Asterisk; check the `server` container and its logs.

### A client does not show `registration ready`

- Check the server IP, four-digit number, and that number's password.
- Confirm that the server is Up and UDP 5060 is allowed from the client LAN.
- Check that `docker compose ps` lists the published UDP 5060 and audio ports.
- If you deleted and recreated an account, use its **new** password.

### A call connects but audio does not work

- Check microphone permissions and your default input/output devices.
- Check UDP 10000-10199 on the server firewall and any client firewall rules.
- Use the server's reachable LAN IP, not a Docker container IP.
- Try headsets on two separate computers.

## Stopping, restarting, and updating

Restart without deleting data:

```sh
docker compose restart server web
```

Stop both services while keeping data:

```sh
docker compose down
```

Start them again:

```sh
docker compose up -d server web
```

After changing code or pulling an update, rebuild the images. For updates that
change server configuration, back up first, then:

```sh
docker compose stop server web
docker compose build server web
docker compose run --rm server configure
docker compose up -d server web
```

`configure` preserves accounts and passwords, regenerates configuration, and
clears registrations so clients register again. It also converts configuration
from the earlier encrypted version to the current SIP/UDP setup.
Do not run `init` again for an update.

Docker configuration advertises the server address saved by `init` for SIP and
audio, not the container's private IP. If the server's LAN IP changes, stop the
server and run `docker compose run --rm server configure --domain NEW_SERVER_IP`,
then start it again. Use the new IP in client commands too.

## Data and backups

Data lives in the Compose **`telefon-data` volume**, usually named
`telefon_telefon-data`, not in your checkout. Both services mount it at
`/var/lib/telefon`. It contains `telefon.sqlite3`, generated configuration under
`etc/`, and runtime/log directories.

```sh
docker volume inspect telefon_telefon-data
```

The volume name's prefix follows your Compose project name. On Docker Desktop,
its storage location is inside Docker's Linux VM.
Data survives container removal, restarts, and image rebuilds.

While the server is running, make a consistent SQLite backup and copy it out:

```sh
docker compose exec server python3 -m server.admin --state /var/lib/telefon backup /var/lib/telefon/backup.sqlite3
docker compose cp server:/var/lib/telefon/backup.sqlite3 ./telefon-backup.sqlite3
```

Choose a new backup filename for subsequent backups: the backup command refuses
to overwrite an existing file. Backups contain credentials; keep them private
and do not commit them.

### Delete everything and start fresh

**Destructive: this deletes all accounts, passwords, and server configuration.**

```sh
docker compose down -v
```

Then repeat the server setup from initialization onward. Old account passwords
will no longer work. Do not use `-v` for an ordinary restart.

## Additional administration and development

### Command-line account management

With the server running:

```sh
docker compose exec server python3 -m server.admin --state /var/lib/telefon list
docker compose exec server python3 -m server.admin --state /var/lib/telefon add 0103 --name Workshop
docker compose exec server python3 -m server.admin --state /var/lib/telefon remove 0103
```

`list` reports provisioned accounts, not live state. Removing an account prevents
new registrations; an already active call may finish.

### Native server installation

Docker is the recommended setup. If you already have Asterisk with PJSIP, SQLite
realtime, and RTP support installed, Python 3.10+ can manage it directly:

```sh
python3 -m server.admin init --domain 192.168.1.50 --module-dir /usr/lib/asterisk/modules
python3 -m server.admin add 0101 --name "Phone A"
python3 -m server.admin add 0102 --name "Phone B"
python3 -m server.admin serve
```

In another terminal, start the web interface with `python3 -m server.admin web`.
Adjust the module directory for your installation. Native state defaults to
[server/var/](./server/var/); place `--state /absolute/path` before the subcommand
to use another directory. Run administration as the same OS user as Asterisk.

### Headless client and tests

`--password-file PATH` reads a regular file owned by you with mode `600` or `400`.
Do not place passwords in command arguments or commit password files.
`--null-audio` avoids microphone/speaker access. Optional `--tone 440` and
`--record PATH.wav` require null audio and are intended for testing.

```sh
make -C client
python3 -W error::ResourceWarning -m unittest discover -s tests -v
```

The default tests cover provisioning, the web interface, and client UDP
registration/SDP. The client protocol test requires a built client and an unused
UDP port 5060.

Full call/audio tests are opt-in and require a locally runnable Asterisk with
the required modules and an unused UDP port 5060:

```sh
TELEFON_INTEGRATION=1 python3 -m unittest discover -s tests -p test_integration.py -v
```

Set `TELEFON_ASTERISK` and `TELEFON_MODULE_DIR` for custom installation paths.
These tests use temporary databases and synthetic tones, not a microphone.
Complete two-way voice calls have not yet been certified by these tests.

The ESP32 SIP logic is portable C++ and can be tested on a computer without
hardware. `make -C esp32/host test` runs scripted SIP tests;
`esp32/host/build/telefon-sim` runs the same logic as a terminal phone against a
real server:

```sh
make -C esp32/host
esp32/host/build/telefon-sim --server 192.168.1.50 --local-ip YOUR_COMPUTER_IP \
  --number 0103 --password-file PATH
```

See [server_client.md](./server_client.md) for the architecture plan.
This is a LAN development gadget, not a production deployment. Selectable audio
devices, exponential reconnect backoff, and broader network/load testing remain
future work. Prebuilt PJSIP packages may link optional crypto libraries internally;
the application still uses unencrypted calls.
