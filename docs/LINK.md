# DeckPult — link layer (USB and Wi-Fi)

How one `Envelope` (`proto/deckpult.proto`) travels between a deck and a host app. Golden examples that every
implementation must reproduce: `tests/link-vectors.json` (written by `scripts/gen-link-vectors.mjs`).
Bluetooth data (GATT) is defined after risk test R1; only its place in the priority order is fixed here.

## Session (the same on every transport)
1. The link opens. The deck sends `Hello`, the host answers `HelloAck`. Both start `seq` at 1.
2. Before `HelloAck` only `Hello`, `HelloAck`, `Ping`, `Pong` and `Error` are valid.
3. The host sends `Ping` every 5 s, the deck answers `Pong`. Either side drops a link on which it received nothing
   valid for 15 s. The deck then discards a half-sent layout.
4. `Hello.protocol_version` differs: the link stays up for the messages of rule 2 only.
5. An encoded `Envelope` is at most 33 024 bytes. A longer one is dropped; the receiver must not allocate for it first.

A deck is identified by `Hello.device_id` (`dp-` + the chip's MAC in 12 lowercase hex digits), a host by
`HelloAck.host_id` (random UUID, created once per installation). The same deck may have several links to one host at
once. It is shown once, and both sides send on the best live link: USB, then Bluetooth, then Wi-Fi. When that link dies
they continue on the next one. Messages are never sent twice. If links lead to different hosts, the deck talks to the
host behind its best link (host slots, D-022, come later).

## USB
The deck's native USB port carries a CDC serial port: next to USB HID on the S3 boards, the built-in USB Serial/JTAG on
the ESP32-C3. The 7B's UART1 connector is for flashing and the log only.

**Which ports the app opens:** USB vendor ID `0x303A` (Espressif) only. It never opens other serial ports: they belong to
other devices. DTR and RTS are both asserted on open and never toggled (other sequences reset the chip). If no valid
`Hello` arrives within 5 s the app closes the port and leaves it alone until it is plugged in again: other ESP32 projects
use the same vendor ID, and flashing tools need the port. A busy port is retried every 5 s.

**Frames.** The port also carries plain-text log lines, so frames are marked with zero bytes, which text never contains:

    0x00  COBS(envelope bytes + CRC-32)  0x00

CRC-32 is the IEEE one (zlib), little-endian, over the envelope bytes. COBS is the standard form without the trailing
zero. The receiver splits the stream at `0x00`. A non-empty piece that is valid COBS with a matching CRC is an `Envelope`;
anything else is log text (the app shows it as log, the deck ignores it). Neighbouring frames may share one zero byte.

**Opening.** A serial port does not tell the deck reliably that an app is listening, so the host opens the session:
it sends `Ping` with `seq` 1, once per second, until `Hello` arrives. The deck (re)starts its session on every `Envelope`
with `seq` 1, answers with `Hello` (not `Pong`) and discards a half-sent layout. It never sends `Hello` unasked on USB.

## Wi-Fi
The host app is a WebSocket server, the deck the client (D-024). One binary message is one packet below.

**Set-up.** The deck learns the network from `WifiConfig`, accepted only over USB or Bluetooth. The app creates a random
32-byte `link_key` **per deck** and keeps it in the system's secret store (Keychain / DPAPI). Removing a deck in the app
deletes its key, and that deck can no longer connect. The deck reports progress with `WifiStatus`. Neither side ever logs
the password or the key. An empty `ssid` makes the deck forget network and key. The deck keeps both in NVS in plain form:
whoever holds the deck and reads its flash can read them.

**Finding the host.** The app advertises `_deckpult._tcp` over mDNS with TXT `id=<host_id>` and its port. The deck looks
for its `host_id`, then falls back to `WifiConfig.host_address`:`port`. URL path: `/deck`. Retries back off from 1 s to
30 s.

**Who may connect.** The server refuses a request that carries an `Origin` header (a web page in a browser), one for any
other path, more than 8 unauthenticated connections, and drops a connection that is not authenticated within 5 s.
An unauthenticated link for browser decks does not exist; the web deck (D-090) gets its own pairing in Phase 3b.

**Handshake and encryption.** Everything after the first two messages is encrypted and authenticated with the link key, so
a stranger in the network can neither press keys nor read layouts (they may contain text to type).

    deck -> host   "DPW1" | length of device_id (1 byte) | device_id | nonce_d (32 random bytes)
    host -> deck   "DPW1" | nonce_h (32 random bytes)

    key(direction) = HKDF-SHA256(ikm = link_key, salt = nonce_d | nonce_h,
                                 info = "deckpult wifi v1 " + direction + " " + device_id, length = 32)
    direction      = "deck-to-host" or "host-to-deck"

    packet n (n = 0, 1, 2, ... per direction)
                   = AES-256-GCM(key(direction), nonce = 4 zero bytes | n as 8 bytes big-endian,
                                 no additional data, envelope bytes) | 16-byte tag

Any malformed, undecryptable or unexpected packet ends the connection, without a reason to the other side. An unknown
`device_id` gets the same answer. The connection counts as authenticated when the first packet decrypts; it must be `Hello`
with the same `device_id`. Only then may it replace an older Wi-Fi link of that deck. There is no forward secrecy: whoever
obtains a link key can read traffic recorded earlier.
