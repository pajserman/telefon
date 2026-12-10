# Flashing the Telefon ESP32 client

This firmware turns an **ESP32 DevKit v1 / ESP32 Dev Module** into a Wi-Fi
phone controlled through USB serial. Incoming calls are answered automatically.
During calls it sends a continuous **440 Hz test tone** to the other phone.
Received call audio is decoded and played through an external **PCM510x I2S
DAC**. Microphone input is still mocked; no microphone is captured.

Flashing, Wi-Fi registration, automatic answering, and bidirectional RTP have
been tested on a physical ESP32-D0WD-V3 with a CP2102 USB adapter.
Other ESP32 variants may require a different board configuration.

## 1. Prerequisites

- ESP32 board and a **USB data cable**, not a charge-only cable.
- **2.4 GHz Wi-Fi** with network access to the Telefon server.
- A running Telefon server and a provisioned four-digit account/password.
  See the [server setup guide](../README.md#1-set-up-the-server).
- [PlatformIO IDE for VS Code](https://platformio.org/install/ide?install=vscode),
  or PlatformIO Core.

For a standalone macOS/Linux CLI installation:

```sh
python3 -m venv ~/.venvs/telefon-platformio
source ~/.venvs/telefon-platformio/bin/activate
python -m pip install platformio
```

Activate that environment again in new terminals before using `pio`.
With the VS Code extension, use **PlatformIO: New Terminal** instead.

All commands below run from this `esp32` folder, which contains
[platformio.ini](platformio.ini):

```sh
cd /path/to/telefon/esp32
```

## 2. Configure Wi-Fi and the phone account

On first setup, copy the template:

```sh
cp telefon_esp32/telefon_config.example.h telefon_esp32/telefon_config.h
```

**If your configuration already exists, edit it instead of overwriting it.**
Use [the template](telefon_esp32/telefon_config.example.h) as a reference:

```c
#define TELEFON_WIFI_SSID "your-wifi-name"
#define TELEFON_WIFI_PASSWORD "your-wifi-password"
#define TELEFON_SERVER_IP "192.168.1.50"
#define TELEFON_NUMBER "0101"
#define TELEFON_PASSWORD "your-phone-account-password"
```

Keep the remaining settings:

```c
#define TELEFON_SIP_PORT 5060
#define TELEFON_RTP_PORT 40000
#define TELEFON_TEST_TONE_HZ 440
```

- Use the server computer's reachable **LAN IPv4 address**, not `localhost`
  or a Docker-internal address. This firmware currently requires an IPv4
  literal, not a DNS hostname.
- The number must contain exactly four digits. Keep the quotes and leading zeros.
- Use a separate account for the desktop phone you will call from.
  Registering another client with the ESP32's number replaces its registration.
- Settings are compiled into the firmware. Change them and reflash when Wi-Fi,
  server address, or credentials change.
- The local configuration is ignored by Git. Never commit it, share it, or
  publish compiled firmware containing your credentials. Git exclusion does
  not encrypt secrets stored on the computer or board.

## 3. Connect and identify the board

Connect the ESP32 by USB, then list serial devices:

```sh
pio device list
```

Typical ports:

| System | Example |
| --- | --- |
| macOS | `/dev/cu.usbserial-0001` or `/dev/cu.SLAB_USBtoUART` |
| Linux | `/dev/ttyUSB0` |
| Windows | `COM3` |

Use the port that appears when you connect the board. The tested board used
`/dev/cu.usbserial-0001`; your port may differ.

## 4. Build and flash

Build without uploading:

```sh
pio run
```

Flash, letting PlatformIO select the port:

```sh
pio run --target upload
```

If several devices are connected, specify the ESP32 port explicitly:

```sh
pio run --target upload --upload-port /dev/cu.usbserial-0001
```

The first build downloads the ESP32 toolchain and Arduino framework.
Wait for `[SUCCESS]`. A successful upload verifies the written data and resets
the board; the firmware then runs automatically, including after power cycling.

If upload stays at `Connecting...`, hold **BOOT** while it connects and release
it once writing begins. On boards that need it, briefly press **EN/RESET**
while holding BOOT. Close any serial monitor before retrying.

## 5. Open the serial monitor

```sh
pio device monitor --port /dev/cu.usbserial-0001
```

Replace the port as needed. The project already configures **115200 baud**,
LF line endings, and sending commands on Enter. Press **EN/RESET** if you
missed startup output.

Expected output includes:

```text
Telefon ESP32 client (DAC receive audio, mock microphone)
auto-answer enabled; sending 440 Hz test tone during calls
Call audio: PCMU -> I2S stereo 48000 Hz; BCK=26 LCK=25 DIN=22
connecting to wifi your-wifi-name
wifi connected ip=...; registering 0101 with ...
registration ready code=200 ready
```

Type commands and press Enter:

| Command | Action |
| --- | --- |
| `status` | Show Wi-Fi, registration, call state, and active RTP counters |
| `dial 0102` | Call another provisioned number |
| `hangup` | End the current call |
| `help` | List serial commands |
| `quit` | Unregister and stop the phone until reset |

Incoming calls need no `answer` command: the firmware answers automatically.
Additional incoming calls while busy are rejected. There is no `list`/phonebook
command in the ESP32 firmware.

For manual answering, add `#define TELEFON_AUTO_ANSWER false` to your local
configuration and reflash. Then use `answer` or `decline` on a ringing call.
Auto-answer remains enabled by default, including with existing configuration
files that do not define this setting.

Exit the PlatformIO monitor with **Ctrl+C**. This does not stop the firmware.

## 6. Verify a call

1. Register a desktop client with a **different number**.
2. From the desktop client, call the ESP32's number.
3. It should answer automatically; the desktop should hear a steady 440 Hz tone.
4. The serial monitor should report:

   ```text
   call incoming code=180 from ...; answering automatically
   call connected code=200 connected
   media active code=0 RTP/PCMU mock tone
   media rtp sent=250 received=245
   ```

5. Speak into the desktop microphone; the DAC should play the received call
   audio. Use a powered speaker or headphone amplifier at low volume, not
   passive headphones directly on the DAC's line output.
   RTP counters and `DAC playback samples=... dropped=...` print approximately
   every five seconds. Increasing sample counts confirm software playback
   activity, not the physical analog signal.
6. Hang up from either client. `status` should return to `call=idle` while
   registration stays ready.

The outgoing tone is transmitted only during an established call, not continuously
while idle. Set `TELEFON_TEST_TONE_HZ` to `0` and reflash to send silence instead;
this does not disable received-call playback.

### Received-call playback

The normal phone build uses BCK GPIO 26, LCK GPIO 25, and DIN GPIO 22.
Supply, SCK, mute, format, and analog output requirements are described below.
Pin overrides in the local configuration apply to both builds.

Playback validates RTP framing and PCMU payload type, decodes 8 kHz mu-law,
and repeats each mono sample six times to feed both 48 kHz, 32-bit I2S channels.
Output gain is one quarter of decoded full scale (approximately -12 dB).
A bounded 200 ms receive queue starts/restarts playback after buffering 40 ms.
Missing audio up to 80 ms is replaced with silence; duplicates/late packets
are discarded. Longer gaps/overflow flush the queue and log a resync.
This is a simple LAN jitter buffer, not a fully adaptive internet audio engine.
All I2S writes are nonblocking; call end/network loss clears queued playback.

The ESP32 has been tested with two real calls delivering received PCMU into the
hardware I2S playback path, including hangup and a subsequent call.
That does not confirm audible analog output on a particular DAC/amplifier.

## Optional PCM510x DAC wiring test

The separate `esp32-dac-test` build sends a continuous **local 440 Hz tone**
to a PCM510x-style I2S DAC. It does not start Wi-Fi, register an account, handle
calls, or play received RTP. Use the normal `esp32dev` build for call playback.

| DAC signal | Default ESP32 pin |
| --- | --- |
| BCK | GPIO 26 |
| LCK / LRCK | GPIO 25 |
| DIN | GPIO 22 |
| GND | GND |

Use the module's documented three-wire I2S mode. On compatible PCM510x modules,
SCK is grounded to use the internal PLL instead of an external master clock.
Module configuration straps/mute settings must also match standard I2S.
Check the exact board documentation: its VIN voltage cannot be determined from
the chip-family name alone. Do not assume every module accepts the same supply,
or change from 3.3 V to 5 V without verifying the module's requirements.
Disconnect power before changing wiring.

Connect analog output to a powered speaker/amplifier's **line input**. Start
with amplifier volume low. This test generates approximately -18 dBFS digital audio on both
channels, but actual loudness depends on amplifier gain.

From this `esp32` folder, flash and monitor:

```sh
pio run -e esp32-dac-test --target upload --upload-port /dev/cu.usbserial-0001
pio device monitor -e esp32-dac-test --port /dev/cu.usbserial-0001
```

Serial should report:

```text
Telefon standalone DAC test (no Wi-Fi or calls)
DAC test: 440 Hz, -18 dBFS, stereo 48000 Hz; BCK=26 LCK=25 DIN=22
```

That confirms driver initialization, not that wiring, power, or analog output
works. Verify the tone by listening at low amplifier volume. The test uses
48 kHz stereo with 32-bit I2S slots, and returns from each poll without waiting
for space in DMA buffers. It repeats after reset; unplug USB/power to stop it.
Serial phone commands are not available in this test build.

Optional pin overrides are `TELEFON_DAC_BCK`, `TELEFON_DAC_LCK`, and
`TELEFON_DAC_DIN` in the local configuration header. The standalone build does
not require that header or account credentials when using the default pins.

Restore normal phone operation by reflashing:

```sh
pio run -e esp32dev --target upload --upload-port /dev/cu.usbserial-0001
```

Normal `pio run` / upload commands continue to select `esp32dev` by default.

## Troubleshooting

| Problem | What to check |
| --- | --- |
| `pio` not found | Activate the CLI virtual environment or use the PlatformIO terminal in VS Code |
| Missing `telefon_config.h` build error | Copy the template into `telefon_esp32` and fill in the settings |
| No USB serial device | Try a data cable/another USB port; check whether the board needs a CP210x or CH340 driver |
| Port busy / upload fails | Close other serial monitors; verify the selected port and try BOOT/RESET |
| Garbled serial output | Use 115200 baud and press RESET |
| Wi-Fi never connects | Check SSID/password and availability of 2.4 GHz Wi-Fi; captive portals are not supported |
| Registration timeout / 408 | Check server IPv4 address, UDP 5060, server availability, and Wi-Fi client isolation |
| Authentication rejected | Confirm number and exact account password in local configuration, then reflash |
| Registered, but no tone | Check the server's advertised LAN address, UDP 10000-10199, and desktop output device; registration alone does not prove RTP works |
| Incoming calls stop reaching ESP32 | Check whether another client registered with the same account |

The server must advertise its reachable LAN address, even when running in
Docker. If it was initialized with the wrong address, run these from the
**repository root on the server computer** (this interrupts active calls):

```sh
docker compose stop server
docker compose run --rm server configure --domain YOUR_SERVER_LAN_IP
docker compose up -d server
```

This preserves existing accounts and passwords.

SIP and RTP are unencrypted. Keep the system on a trusted LAN or private VPN.

## Firmware structure and adding hardware controls

The phone is one service in a cooperative application loop, not the whole
application. Hook-switch GPIOs and rotary decoding have not been implemented;
only the DAC pins are assigned.

| Module | Responsibility |
| --- | --- |
| [telefon_esp32.ino](telefon_esp32/telefon_esp32.ino) | Application wiring: build configuration, initialize services, poll them |
| [phone_service.h](telefon_esp32/phone_service.h) / [phone_service.cpp](telefon_esp32/phone_service.cpp) | ESP32 Wi-Fi connection, reconnects/address changes, UDP sockets, packet delivery, clock/random adapter |
| [sip_phone.h](telefon_esp32/sip_phone.h) / [sip_phone.cpp](telefon_esp32/sip_phone.cpp) | Arduino-independent SIP state machine, high-level call controls, Digest, RTP validation and PCMU receive callback |
| [serial_console.h](telefon_esp32/serial_console.h) / [serial_console.cpp](telefon_esp32/serial_console.cpp) | Optional terminal input, event logging, status, and periodic media counters |
| [md5.h](telefon_esp32/md5.h) / [md5.cpp](telefon_esp32/md5.cpp) | Digest hashing; no GPIO, Wi-Fi, or UI logic |
| [dac_test.h](telefon_esp32/dac_test.h) / [dac_test.cpp](telefon_esp32/dac_test.cpp) | Standalone, nonblocking I2S tone diagnostic; separate from call audio |
| [call_audio.h](telefon_esp32/call_audio.h) / [call_audio.cpp](telefon_esp32/call_audio.cpp) | PCMU decoding, bounded receive buffering, loss handling, and stereo call playback |
| [i2s_output.h](telefon_esp32/i2s_output.h) / [i2s_output.cpp](telefon_esp32/i2s_output.cpp) | Shared nonblocking I2S driver used by either playback or the standalone diagnostic |
| [host/](host/) | Simulator and tests; never uploaded |

### Public call controls

The sketch's `phone` object is a `telefon::PhoneService`. Hardware input modules
should use its existing `SipPhone` interface rather than construct SIP messages:

```cpp
telefon::SipPhone& calls = phone.calls();

// Invoke only the operation corresponding to a decoded input event:
calls.dial("0102");  // A complete four-digit number, with leading zeros.
calls.answer();      // Accept a ringing incoming call.
calls.decline();     // Reject a ringing incoming call.
calls.hangup();      // Cancel dialing or end a current call.
```

These are separate examples, not a sequence to run on every loop iteration.
Each action returns `bool` and reports invalid operations through the event
handler. Registration is available as `calls.registered()`, call state as
`calls.callState()`, and RTP counters as `calls.media()`.
`calls.stop()` unregisters the entire phone; do **not** use it for the ordinary
hook-switch hangup action.

Keep network lifecycle methods (`start`, `suspend`, packet delivery, and core
`poll`) inside `PhoneService`. Other application components use the high-level
controls only. The phone service currently owns the board's Wi-Fi connection;
other modules must not independently reconfigure Wi-Fi.

### Where hook and rotary processing belong

Add separate modules for:

- **Hook/buttons:** sample GPIOs, debounce transitions, and produce one action
  per meaningful transition. Do not repeatedly call `answer()` or `hangup()`
  while an input stays at the same level.
- **Rotary decoder:** collect/timestamp pulse edges, filter bounce, recognize
  each digit, preserve zeros, and assemble a complete destination.
- **Application policy:** map hook/rotary events to call controls. For example,
  lifting the handset may answer an incoming call, while replacing it hangs
  up and clears any partially dialed number.

Do not put these in the SIP parser, MD5 implementation, or serial console.
Keep digit decoding independent of telephony so it can be tested using recorded
edge timestamps without Wi-Fi or a server.

Once those modules exist, the application loop should follow this shape
(illustrative pseudocode, not additional implemented APIs):

```text
poll hook inputs and rotary decoder
map newly decoded input events to phone.calls() actions
phone.poll()
audio.poll()
console.poll()       # optional diagnostics
yield briefly
```

Call each component frequently and let it return promptly. Use elapsed-time
state machines for debounce, pulse gaps, and number assembly; do not use
`delay()` or wait loops to collect an entire digit/number. The current loop
yields for 1 ms; RTP is scheduled at 20 ms intervals.

Packet handling is bounded to 8 SIP and 16 RTP packets per service poll.
The console reads at most 64 bytes per poll, so continuous serial input cannot
consume the entire loop. Wi-Fi setup does not wait in a connection loop;
socket-bind failures are reported and retried at one-second intervals.
These limits support cooperative scheduling, not hard real-time guarantees.

If precise rotary edge capture needs GPIO interrupts, only capture timestamps
and levels into an ISR-safe bounded buffer there. Drain it and decode in the
main loop. Handle overflow explicitly. **Never call phone methods, allocate
strings, log to Serial, or access Wi-Fi from an ISR.** All phone state is owned
by the main loop, not thread-safe. If using another FreeRTOS task later, deliver
events through a queue to that loop instead of calling the phone concurrently.

Set `TELEFON_AUTO_ANSWER` to `false` when hook/button logic should decide when to
answer. This leaves the current auto-answer/tone test behavior available without
mixing hardware policy into the protocol implementation.

### Phone events and optional console

`PhoneService` takes an event-handler function and an optional PCMU callback at
construction. The sketch's event handler resets call audio on media start,
call end, and registration offline, then forwards events to
`telefon::SerialConsole::printEvent`. Its PCMU callback feeds `CallAudio`.
To add LEDs, ringing outputs, or another UI, extend the application handler
without removing those playback lifecycle resets.

Events include registration ready/offline, incoming/ringing/connected/ended,
media active, and errors. Callbacks run synchronously during phone processing:
keep them brief, copy any detail text you need to retain, and defer resulting
call actions until normal loop processing rather than re-entering the phone
inside a callback.

The console is optional: removing its object and poll call does not stop
registration, incoming calls, or RTP. Supply your own event handler so errors
remain visible. Real microphone capture is still future work; outgoing audio
remains a generated network tone. Keep `audio.poll()` running for received
call playback.

## Host-side tests without a board

From this `esp32` folder:

```sh
make -C host test
```

These tests cover the portable SIP core, including automatic answering and
440 Hz tone generation. Adapter tests use small Arduino/Wi-Fi fakes to check
operation without the console, reconnection/address changes, socket-bind retry,
serial line recovery, and per-poll work limits. They do not replace physical
upload or Wi-Fi testing. The modular firmware must be reflashed to update a
board running an earlier build.
DAC tests check continuous 440 Hz stereo samples, level, partial/DMA-blocked
writes, and error cleanup without recording an audio file.
Call-playback tests cover RTP header extensions/padding and malformed packets,
PCMU decode levels, stereo sample repetition, sequence/timestamp wraparound,
packet loss/duplicates, buffer overflow, partial writes, and reset to silence.
