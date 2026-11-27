
The system has **two separate paths**:

1. **Telephony:** SIP controls calls; RTP carries audio.
2. **Administration:** Python manages accounts, the web interface, and the phonebook.

**Python never carries your call audio. Asterisk does.**

## 1. The overall layout

```text
Mac client A                    Server computer                    Mac client B
┌──────────────┐              ┌──────────────────────┐            ┌──────────────┐
│ C + PJSIP    │── SIP/UDP ───│ Asterisk             │── SIP/UDP ─│ C + PJSIP    │
│              │── RTP/UDP ───│ Call routing + audio │── RTP/UDP ─│              │
└──────────────┘              │                      │            └──────────────┘
       │                      │ SQLite database      │
       └── HTTP phonebook ────│ Python phonebook     │
                              │                      │
Browser ─────── HTTP ─────────│ Python web interface │
                              └──────────────────────┘
```

The server runs **three Docker containers**, defined in `compose.yaml`:

| Service | What it does | Port |
|---|---|---|
| `server` | Runs Asterisk: registration, call routing, audio relay | UDP 5060 and 10000–10199 |
| `web` | Account management and live state display | TCP 8080, localhost only |
| `phonebook` | Returns phone numbers and display names | TCP 8081, LAN-accessible |

All three share the same persistent SQLite database through a Docker volume.

## 2. What the database contains

The database structure is in `schema.sql`.

| Table | Purpose |
|---|---|
| `extensions` | Phone number and human-readable name |
| `ps_auths` | Username and password |
| `ps_endpoints` | Call policy: codec, authentication, transport, routing |
| `ps_aors` | Registration policy, including contact limits and expiry |
| `ps_contacts` | Current registered address of each phone |
| `settings` | Server configuration, including its advertised address |

An important distinction:

- **Account:** “Phone `0101` exists.”
- **Registration:** “Phone `0101` is currently reachable at this IP and port.”
- **Call:** “Phone `0101` currently has an active call.”

These are different things. An account remains in the database even when its phone is switched off.

## 3. What happens when you create an account

When you add `0101` through the CLI or web interface, Python:

1. Validates the four-digit number and display name.
2. Generates a password.
3. Creates the authentication, endpoint, and registration-policy records.
4. Stores the display name.
5. Commits the changes together in a database transaction.

Asterisk reads those records through its **SQLite realtime backend**. Therefore, adding accounts does not require restarting Asterisk.

SQLite is a file, not another database server. WAL mode allows readers alongside a writer, and database operations have bounded lock timeouts.

## 4. What happens when a client starts

The Mac client is written in C, but **PJSIP handles the actual SIP protocol**. Its PJSUA API also manages codecs and audio devices.

The client’s controller is `phone.c`.

Starting:

```sh
client/build/telefon --server 192.168.1.50 --number 0101
```

causes the client to:

1. Read the password.
2. Initialize PJSIP.
3. Open a UDP socket for SIP.
4. Configure PCMU audio.
5. Send a SIP **REGISTER** request to the server on UDP 5060.

Registration looks roughly like this:

```text
Client                          Asterisk
  │                                │
  │ REGISTER: I am 0101             │
  │───────────────────────────────>│
  │                                │
  │ 401: Prove it using this nonce  │
  │<───────────────────────────────│
  │                                │
  │ REGISTER + Digest response     │
  │───────────────────────────────>│
  │                                │
  │ 200 OK                         │
  │<───────────────────────────────│
```

The initial **401 is normal**, not a failed login. It asks the client to authenticate.

### Does the client send the password?

For SIP registration, it sends a **Digest response calculated using the password**, rather than sending the literal password.

However, this is authentication—not encryption. Calls remain unencrypted, and passwords are stored in the server database.

After successful registration, the client prints:

```text
registration ready code=200 ready
```

Asterisk stores the client’s contact address. The client periodically refreshes its registration, and Asterisk uses SIP OPTIONS requests to check reachability.

## 5. What happens when you type `dial 0102`

The client sends a SIP **INVITE**, approximately addressed to:

```text
sip:0102@192.168.1.50:5060
```

The INVITE includes **SDP**, which describes the audio session:

- Supported codec: PCMU.
- Client audio IP address.
- Client RTP port.
- Audio direction and packet timing.

Asterisk then executes the routing rules in `extensions.conf`:

1. Checks that the caller is an authorized account.
2. Checks that `0102` exists.
3. Sets the caller number from the authenticated endpoint.
4. Finds `0102`’s registered contact.
5. Creates a separate outgoing call to that contact.
6. Allows up to 30 seconds for an answer.

Asterisk is not merely forwarding one packet: it manages **two call legs**, one to each client.

```text
Client A                  Asterisk                  Client B
   │                         │                         │
   │ INVITE 0102             │                         │
   │────────────────────────>│                         │
   │                         │ INVITE                  │
   │                         │────────────────────────>│
   │                         │ 180 Ringing             │
   │                         │<────────────────────────│
   │ 180 Ringing             │                         │
   │<────────────────────────│                         │
   │                         │                         │
   │                         │ 200 OK after "answer"   │
   │                         │<────────────────────────│
   │ 200 OK                  │                         │
   │<────────────────────────│                         │
   │                         │                         │
   │       ACK acknowledgements complete setup         │
```

Typing `decline` rejects an incoming call. Hanging up an established call sends **BYE**; cancelling an unanswered outgoing call uses **CANCEL**.

## 6. How audio travels

Once the call is established, audio travels separately from SIP:

```text
Microphone A → PCMU → RTP → Asterisk → RTP → decode → Speaker B
Microphone B → PCMU → RTP → Asterisk → RTP → decode → Speaker A
```

The audio format is:

- **PCMU / G.711 μ-law**
- 8,000 samples per second
- Mono
- 20 ms per packet
- 160 encoded audio bytes per packet

Asterisk uses UDP ports **10000–10199** for its media sessions.

We configure `direct_media=no`, so audio passes through Asterisk rather than directly between clients. On the desktop, PJSIP connects the microphone and speaker when the call is confirmed and media is active.

**“In call” does not prove that microphone audio is working.** Your permission problem demonstrated that: signaling succeeded while macOS prevented audio input.

RTP prioritizes timely delivery; lost audio packets are generally not retransmitted. SIP, in contrast, has transaction retransmission handling over UDP.

## 7. How `list` works

The desktop phonebook command uses **HTTP**, not SIP:

```text
Client: list
    │
    └── GET http://SERVER_IP:8081/phonebook
                         │
                         └── Python reads SQLite
                                  │
                                  └── Returns numbers and names
```

The result is UTF-8 text with a number and name on each line.

This request is asynchronous, so the client continues processing SIP while fetching it. Each `list` fetches fresh data.

The phonebook endpoint:
- Includes offline accounts.
- Does not return passwords or call state.
- Cannot modify accounts.
- Has no login in this trusted-LAN setup.

## 8. How the web interface works

The browser talks to Python over HTTP on localhost port 8080.

Python:
- Reads and updates account records in SQLite.
- Retrieves live endpoint state through Asterisk’s local control socket.
- Supplies state updates to the browser every five seconds.
- Includes passwords in the administration page, revealed using **Show password**.

The web interface does **not** use a public Asterisk management port. It accesses the control socket through the shared volume.

The administration page has no login, which is why it remains localhost-only. The LAN phonebook is a separate service and cannot access its administration routes.

## 9. Where the ESP32 fits

The ESP32 implements the same network protocols:

```text
ESP32 → SIP/UDP → Asterisk
ESP32 → RTP/UDP → Asterisk
```

Unlike the Mac client, its firmware uses our small SIP implementation instead of PJSIP. Currently, it sends a synthetic tone and counts incoming RTP packets.

**Asterisk does not need to know whether the phone is a Mac or an ESP32.** It sees an authenticated SIP endpoint using a compatible audio format.