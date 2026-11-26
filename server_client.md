# Telefon: central server and generic client

**Language decision:** write the generic client in **C (C17)** and the server administration tools in **Python 3**. C lets the client call PJSIP's `pjsua-lib` directly for signaling and audio without a language binding. Python fits the server-side work we need to write: validating extensions, updating the phonebook, and reporting status. Configure **Asterisk** to route calls and carry audio; do not write a custom call server in either language.

**Database decision:** use **SQLite** for persistent server data. Asterisk accesses it through its native `res_config_sqlite3` realtime backend, and the Python admin tools use the standard-library `sqlite3` module. There is no separate database service, ODBC driver, or database login to configure.

**LAN transport decision:** use **SIP over UDP on port 5060** and **unencrypted RTP audio**. No certificates, TLS setup, or encrypted media are needed for this gadget. Keep SIP Digest authentication for extension ownership. It does not encrypt signaling or speech; anyone able to capture LAN traffic may listen to calls.

Clients interoperate through SIP and the media profile below, not through shared C code. The first useful demonstration is two laptops on the guild LAN: `0101` dials `0102`, the second laptop rings, and two people can answer, talk in both directions, and hang up. Then replace one laptop client with a standard SIP softphone and repeat the call.

This plan covers the central server, its phonebook and administration, and the generic client described in the [project README](./README.md). Hardware integration, public telephone numbers, voicemail, conferencing, and calls over the public Internet are out of scope for the first release.

## Implementation baseline

The repository now includes [server configuration and provisioning](./server/),
a [C desktop client](./client/), and [tests](./tests/). Follow the
[README setup instructions](./README.md#server-and-desktop-client) to run them.
The implementation starts directly with SQLite-backed accounts rather than
maintaining a separate static-account phase. Live contacts are also stored in
SQLite under Asterisk's control so provisioning can delete stale contacts when
removing a number. The web interface, live-status aggregation, selectable audio
devices, exponential reconnect backoff, and load testing remain future work.

## 1. What runs where

| Component | Responsibility |
| --- | --- |
| Asterisk with `res_pjsip` | Authenticate devices, keep track of their current addresses, look up dialed numbers, ring the called device, and bridge the two audio streams. |
| Phonebook and provisioning | Store which extensions exist and who may register them in a local SQLite database. A Python admin CLI manages these records; phones do not need Python or database access. |
| Generic desktop client | Register with the server, dial or answer calls, and connect the microphone and speaker to the call. The CLI is one user interface for the client, not part of its wire protocol. |

```text
Laptop A (0101)  <-- SIP/UDP: call control -->  Asterisk  <-- SIP/UDP -->  Laptop B (0102)
Laptop A         <======== RTP audio =======>  Asterisk  <==== RTP ====>  Laptop B
                                                  |
                                       provisioned extensions
```

Asterisk already implements registration, call transactions, ringing, and hangup. Using it avoids inventing a signaling protocol and makes an independent softphone useful as a test oracle. Keep media on the server (`direct_media=no`) in v1: the two devices need to reach the server, not each other. The trade-off is that every call consumes server bandwidth and ends if the server stops. WebRTC is worth revisiting if browser calling becomes a requirement; a browser admin page alone does not require it.

## 2. The contract for any client

| Part | First-release profile |
| --- | --- |
| Identity | Four decimal digits, stored as **text** so leading zeros survive. `0102` addresses `sip:0102@<server-domain>`. One credential and one active registration per extension. |
| Signaling | SIP over UDP. Register using SIP Digest credentials. Use SIP registration refresh and expiry rather than a custom heartbeat. No certificate exchange is needed. |
| Media | SDP offer/answer; **PCMU (G.711 mu-law), 8 kHz, mono**, with 20 ms packets as the target. Use plain RTP on both call legs. |
| Reachability | A server DNS name or IPv4 address, a reachable SIP listener on UDP 5060, and a configured UDP media port range. Confirm the guild VLAN/firewall permits bidirectional media to that range. Public NAT traversal is not an MVP assumption. |

The phonebook is deliberately **not** a static number-to-IP file. It maps `0102` to an authorized SIP identity. When `0102` registers, Asterisk learns its current contact address and transport. If the laptop moves, it registers again; nobody edits the phonebook. A known number with no live contact is *offline*, not an unknown number.

### A call from 0101 to 0102

1. Both clients `REGISTER`. Asterisk challenges each client and accepts the authenticated registration. A desktop shows **ready** only after success.
2. The caller enters `dial 0102`. Its client sends an `INVITE` with an SDP offer to the server. Asterisk uses the authenticated caller's extension as its identity, validates the destination against the local phonebook, and invites `0102` at its registered contact.
3. `0102` alerts its user and signals ringing (`180 Ringing`). Answering completes the `200 OK` / `ACK` exchange on each leg. Only then connect the microphone and playback device. Speech now flows in both directions through Asterisk.
4. Before answer, the caller can cancel (`CANCEL`) or the recipient can decline. After answer, either party can end the call (`BYE`). The local UI returns to ready and releases the audio device. Let the SIP library handle transaction timing, including an answer that crosses a cancellation.

Use a 30-second ringing timeout as the initial policy. Return distinct user-visible results for an unknown number, a known but unavailable phone, busy, declined, no answer, or incompatible media. Configure and test the dialplan's mapping of downstream results rather than assuming the server forwards every response unchanged. Each reference client handles one call at a time: reject a second incoming call as busy and disable local dialing during an existing call. Other extensions can still call each other.

## 3. Central server and live administration

- **Bootstrap:** pin a supported Asterisk release on a Linux server. Configure one UDP transport, a bounded RTP port range, and two test endpoints. Use a shared endpoint profile (PCMU, plain RTP, no direct media) and a dialplan context that routes only provisioned local extensions. Do not enable guest calls, trunks, or arbitrary URI forwarding.
- **Durable phonebook:** after proving the first call, use Asterisk PJSIP Realtime with the native `res_config_sqlite3` backend. Map PJSIP's realtime endpoint, auth, and AOR families to the SQLite tables through Asterisk's realtime and Sorcery configuration. Maintain explicit SQLite-compatible schema migrations matching the pinned Asterisk version's required fields. An extension has an endpoint (call policy), an auth record (credential), and an address-of-record or AOR (where to register). Use the extension as the stable key; keep display labels as metadata. Leave live contacts and call channels under Asterisk's control.
- **SQLite access:** run Asterisk and the admin tools on the same host, using the same database file on local disk. Enable WAL mode to allow readers alongside a writer, keep write transactions short, and configure bounded busy timeouts for both applications. Set Asterisk's SQLite backend to `batch=0`: its default write batching can otherwise block writes from the Python connection. Report lock timeouts and failed transactions explicitly. Restrict access to the database and its directory, including WAL/SHM sidecar files; keep generated database files out of version control. SQLite permits one writer at a time, which fits infrequent provisioning changes; audio does not pass through the database.
- **Provisioning:** implement `telefon-admin add 0103 --name Workshop`, `remove 0103`, and `list`. `add` validates and reserves the number, generates a unique credential, and writes the endpoint/auth/AOR records in one transaction. Show the credential to the operator once. Set the AOR contact limit to one and define replacement on authenticated re-registration. Ensure realtime lookups see additions and removals without a process restart or stale configuration cache.
- **Removal policy:** revoke new registrations and new calls in either direction immediately; an already answered call may finish. Check that the *caller* and the *destination* are still provisioned at call setup so an old contact does not retain dialing rights. Clear stale contacts before reassigning a number and issue a fresh credential.
- **Status:** distinguish *provisioned*, *registered*, and *in a call*. Combine phonebook records with Asterisk's live contact and channel status; do not infer an active call from the existence of an IP address. Start with the CLI. An optional operator-only web page can reuse the same provisioning and status functions to add/remove numbers and see connections without exposing database or Asterisk management credentials to the browser.
- **Operation:** back up provisioning data and server configuration, using SQLite's online backup API (available through Python) rather than copying a live database file without its WAL. Restrict access to credentials, and keep the database and management interface off the client network. Log call outcomes and registration failures, not passwords or audio. Monitor live contacts, concurrent calls, media ports, and packet loss. **Calls are unencrypted; keep the service on the trusted LAN.**

## 4. Generic client design

Use `pjsua-lib` for SIP transactions, SDP, RTP, codecs, jitter buffering, and audio-device access. Verify the chosen build includes UDP, PCMU, and a desktop audio backend. Keep three small parts separate:

| Part | Interface and behavior |
| --- | --- |
| Call controller | Expose `register`, `dial(number)`, `answer`, `decline`, and `hang_up`. Translate library callbacks into registration, incoming call, ringing, connected, and ended-with-reason events. Track calls by handle so a late event cannot tear down a newer call. |
| Audio adapter | Select input/output devices and connect both directions of the library's media bridge only when the call is active. Support a test tone source and capture sink in place of microphone/speaker for repeatable tests. Surface device errors rather than showing a working call with silent audio. |
| Desktop CLI | Accept the server domain, extension, and audio-device selection via configuration. Obtain the secret from a protected store or prompt, not a command-line argument. Display state changes and call outcomes. Incoming calls require an explicit answer. |

Track registration separately from call state: `offline -> registering -> ready`, and `idle -> outgoing or incoming -> connected -> idle`. Unanswered calls go directly back to idle. On loss of connectivity, show the registration loss, bound the time spent waiting for a dead call using transport/media timeouts, release audio resources, and retry registration with capped backoff. Never redial automatically. Another client can implement the same SIP/media profile without sharing the C code or this UI.

## 5. Implementation order and checks

| Milestone | Work | Exit check |
| --- | --- | --- |
| 1. Prove the server profile | Configure the LAN server, UDP transport, dialplan, and static extensions `0101` and `0102`. Use two existing SIP softphones before writing any client code. | Each can dial the other by number, ring, answer, exchange speech, and hang up using SIP/UDP and plain RTP. |
| 2. Build the reference client | Implement registration and call events first, then microphone/playback and CLI commands. | Make calls in both directions between the CLI and a standard softphone, then between two CLI instances. Verify cancel before answer, decline, timeout, busy, unknown number, and offline number. A subsequent call must work without restarting either client. |
| 3. Add live provisioning | Create the SQLite schema, move the same two accounts to realtime storage, then implement the admin commands and status view. | During a call, add `0103`, register it, and observe its status. Exercise provisioning while clients refresh registrations; writes must complete or report an explicit bounded error, never leave partial accounts. Remove a number and check revocation from the previously registered client as well as a fresh registration. The unrelated call must not drop. Restart the server: numbers persist and clients re-register. Restore an online backup and verify the provisioned accounts are present. |
| 4. Validate on the guild network | Run headless clients with different tones in each direction; repeat with headsets on two laptops. Exercise authentication failures, a disconnected laptop, and server restart. | Detect each peer's tone at the opposite sink; no one-way or cross-call audio. Rejected credentials must not produce a ready client. A dropped client eventually goes offline and can call again after reconnecting. |
| 5. Size and hand over | Start with a proposed lab target of 20 registered clients and 5 simultaneous calls; revise it after measuring the actual server and LAN. Record setup, firewall rules, provisioning, backup/restore, and client build steps. | Sustain the target for 10 minutes while another device registers. Record CPU, network traffic, loss, and call failures. A second operator can follow the runbook to add a number and complete a two-laptop call. |

For sizing, PCMU at 20 ms sends 160 bytes of voice 50 times a second: 64 kbit/s per direction **before** headers. A relayed two-party call therefore costs the server about 128 kbit/s inbound **and** 128 kbit/s outbound before network overhead. Use the measured results, not just the codec rate, to set the call limit and media port range.

The first deliverable should be the reproducible two-softphone call from milestone 1. It isolates server and network problems before the team has to debug its own client.
