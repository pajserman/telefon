# Windows 11 Python client

A Tkinter desktop window using PJSIP's PJSUA2 bindings for SIP, microphone,
speaker playback, PCMU encoding, RTP, and jitter buffering. Python owns the
window and phonebook; it does not reimplement SIP or audio codecs.
The existing Mac and ESP32 clients and server need no changes.

## Install on your HP

These instructions target **Windows 11 x64 (Intel/AMD), CPython 3.12 64-bit**.
Install [Python 3.12 for Windows](https://www.python.org/downloads/windows/)
with Tcl/Tk and the Python launcher enabled. Python 3.13/3.14 and Windows ARM64
are not supported by the pinned binary dependency.

Copy/check out this project on the laptop. In PowerShell, from the project root:

```powershell
cd python_client
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install --only-binary=:all: --require-hashes -r requirements.txt
.\.venv\Scripts\python.exe telefon.py
```

No PowerShell activation or execution-policy change is needed.
After setup, double-click `start.bat` to launch again.

The pinned `pjsua2-wheel` package is a **community-maintained Windows build**,
not an official Teluu binary. Its CPython 3.12 x64 wheel is hash-pinned.
It bundles native PJSIP and runtime components; no C++ compiler is needed.
PJSIP is GPL-2.0-or-later / commercially licensed: review its licensing before
redistributing a packaged application. Upstream documentation:
[PJSUA2](https://docs.pjsip.org/en/latest/pjsua2/),
[wheel package](https://pypi.org/project/pjsua2-wheel/2.15.3/).

## Connect and call

1. Put the HP and server on the same trusted LAN.
2. On the server, create a **separate four-digit account** for this laptop using
   the existing web administration. Do not reuse the number of another running
   Mac/ESP32 client: the server permits one registration per number.
3. Enter the **server computer's LAN IPv4 address**, laptop account number, and
   that account's password. Do not use `localhost`, a URL, or the HP's own IP.
4. Click **Connect** and wait for **Registered as ...**. Invalid credentials and
   server failures appear in the registration status; Disconnect before retrying
   with different settings.
5. Enter another phone's four-digit number and click **Call**, or double-click
   its phonebook row. **Answer** / **Decline** handle an incoming call;
   **Hang up** also cancels an outgoing call while it is ringing.
6. **Disconnect**, or close the window, to hang up and unregister.

Passwords are never saved to a file or logged. The password field is cleared
after connection starts and on disconnect. The native SIP engine retains the
credentials in memory while connected; Python cannot guarantee secure memory
erasure.

The phonebook loads after registration. **Refresh** fetches names and numbers
from `http://SERVER:8081/phonebook` without transmitting your password.
A directory failure does not interrupt calls. Old entries are marked as
potentially outdated until refresh succeeds. Incoming calls ring the system
bell and bring the window forward (subject to Windows focus restrictions).

## Microphone, speakers, and network

- Uses the Windows **default recording and playback devices**. Choose your
  headset in Settings > System > Sound before launching Telefon. There is no
  in-app device selector. Restart after changing devices if necessary.
- In Settings > Privacy & security > Microphone, enable microphone access and
  **Let desktop apps access your microphone**.
- If Windows Firewall prompts for Python, allow it on **Private networks only**.
  The client uses dynamically allocated UDP signaling/media ports; allow the
  virtual environment's Python executable rather than only local port 5060.
- The server must allow UDP 5060, UDP 10000-10199, and TCP 8081 from the LAN.
  Its advertised SIP/media address must be its reachable LAN IP (see the root
  README's server address configuration instructions).
- Use a headset to avoid acoustic feedback. The ESP32's normal phone firmware
  still sends a mock 440 Hz tone rather than microphone audio. Its standalone
  DAC-test firmware cannot receive calls.
- Calls and phonebook traffic are **unencrypted**. Do not expose this to the
  Internet or an untrusted network.

## Validation and limitations

Verified against the running Asterisk server using Python 3.14 / PJSIP 2.17
on macOS with null audio devices: registration, live phonebook, calls in both
directions, two-way RTP packet flow, ringing cancellation, decline, remote
hangup, unknown-number errors, wrong-password rejection, and disconnect/reconnect.
The Windows wheel's
download/hash and required API surface were checked separately.

The Windows window and physical microphone/speaker have **not** been validated.
Local GUI verification was blocked by the development Python lacking Tk.
Windows hardware/audio validation must be done on the HP: connect two different
accounts, call in both directions, check both microphone and speaker, cancel
while ringing, decline, hang up from either end, then disconnect/reconnect.
Also check wrong credentials and an offline destination.

The setup intentionally targets one known Windows/Python architecture rather
than silently compiling native dependencies. On another OS, a matching native
`pjsua2` build is required; the Windows requirements file is not portable.
