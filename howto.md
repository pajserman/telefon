

You need **one server and two client instances** on the same LAN. The server setup targets **Linux with Docker Compose**; your Mac can run the client.

## 1. Start the server

On the Linux machine, open the project directory. Replace `192.168.1.50` with that machine’s LAN IP:

```sh
docker compose build
docker compose run --rm server init --domain 192.168.1.50
docker compose run --rm server add 0101 --name "Phone A"
docker compose run --rm server add 0102 --name "Phone B"
docker compose up -d server
```

**Save the password printed for each number.** Only run `init` once.

Allow **UDP 5060** and **UDP 10000–10199** through the server’s firewall.

## 2. Build the client on your Mac

From the project directory:

```sh
brew install pjproject pkg-config
make -C client
```

The dependencies are already installed on your current Mac.

## 3. Connect both phones

In one terminal:

```sh
client/build/telefon --server 192.168.1.50 --number 0101
```

Enter Phone A’s password.

On another computer—or a second terminal for initial testing:

```sh
client/build/telefon --server 192.168.1.50 --number 0102
```

Enter Phone B’s password. Both should display:

```text
registration ready
```

## 4. Make a call

In Phone A’s terminal:

```text
dial 0102
```

When Phone B displays `call incoming`, type:

```text
answer
```

Talk using the default microphone and speaker. **Two computers with headsets are recommended**; two terminals on one Mac share the same audio hardware.

Other commands:

| Command | Action |
|---|---|
| `hangup` | End the call |
| `decline` | Reject an incoming call |
| `quit` | Close that client |

## 5. Stop or inspect the server

```sh
docker compose logs -f server
docker compose stop server
```

**Status:** the client builds and protocol tests pass, but a complete Asterisk voice call has not yet been verified. Full instructions are in `README.md`.