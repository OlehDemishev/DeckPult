# DeckPult — link layer (USB, Bluetooth and Wi-Fi)

How one `Envelope` (`proto/deckpult.proto`) travels between a deck and a host app. Golden examples that every
implementation must reproduce: `tests/link-vectors.json` (written by `scripts/gen-link-vectors.mjs`).
The Bluetooth part is provisional until risk test R1 has been passed on a board.

## Session (the same on every transport)
1. The link opens. The deck sends `Hello`, the host answers `HelloAck`. Both start `seq` at 1.
2. Before `HelloAck` only `Hello`, `HelloAck`, `Ping`, `Pong` and `Error` are valid.
3. The host sends `Ping` every 5 s, the deck answers `Pong`. Either side drops a link on which it received no decodable
   `Envelope` for 15 s. The deck then discards a half-sent layout.
4. `Hello.protocol_version` differs: the link stays up for the messages of rule 2 and, over USB, for a firmware
   update only (docs/FIRMWARE-UPDATE.md).
5. An encoded `Envelope` is at most 33 024 bytes. A longer one is dropped; the receiver must not allocate for it first.
6. `Hello` with a malformed `device_id` gets `Error` and no `HelloAck`. `WifiStatus` goes out on the best link, after its
   `HelloAck` and on every change, `LayoutState` after it and whenever `proto/deckpult.proto` says.
7. One large message at a time: after an `Envelope` of more than 1 KB (a `LayoutPage`, an `IconChunk`) the host sends `Ping` and waits until
   an `Envelope` with `ack` >= the large one's `seq` arrives before it sends another large one. The deck handles messages in
   order, so the `Pong` says that the page is stored (or follows its `Error`). Without this rule the deck's receive
   buffers overflow while it writes flash. After `LayoutCommit` the same `Ping` confirms the new layout. `FirmwareChunk` needs
   no `Ping`: its `FirmwareStatus` is the answer to wait for. No answer within
   15 s is rule 3.

A deck is identified by `Hello.device_id` (`dp-` + the chip's MAC in 12 lowercase hex digits), a host by
`HelloAck.host_id` (random UUID, created once per installation). The same deck may have several links to one host at
once. It is shown once, and both sides send on the best live link: USB, then Bluetooth, then Wi-Fi. When that link dies
they continue on the next one. Messages are never sent twice.

If links lead to different hosts, one of them is active: the one the user chose on the deck while it is connected, else the
one behind the best link; among several on Bluetooth the one that was active stays so. The deck talks to the active host and answers messages from the others, except those of rule 2,
with `Error` `UNEXPECTED_MESSAGE`. A host that becomes active gets `WifiStatus` and `LayoutState` and sends its values again. After that error the macOS app sends no `TileUpdate` on that link until the next `LayoutState`.
Keyboard reports never go out on a link whose session belongs to another host than the active one.

## USB
The deck's native USB port carries a CDC serial port: next to USB HID on the S3 boards, the built-in USB Serial/JTAG on
the ESP32-C3. The 7B's UART1 connector is for flashing and the log only.

**Which ports the app opens:** USB vendor ID `0x303A` (Espressif) only. It never opens other serial ports: they belong to
other devices. DTR and RTS are both asserted on open and never toggled (other sequences reset the chip). If no valid
`Hello` arrives within 5 s the app closes the port and leaves it alone until it is plugged in again: other ESP32 projects
use the same vendor ID, and flashing tools need the port. A busy port is retried every 5 s, and so is a port on which a
deck did answer but then fell silent. A failing DTR/RTS call is not fatal (pseudo terminals have none).

**Frames.** The port also carries plain-text log lines, so frames are marked with zero bytes, which text never contains:

    0x00  COBS(envelope bytes + CRC-32)  0x00

CRC-32 is the IEEE one (zlib), little-endian, over the envelope bytes. COBS is the standard form without the trailing
zero. The receiver splits the stream at `0x00`. A non-empty piece that is valid COBS with a matching CRC is an `Envelope`;
anything else is log text (the app shows it as log, the deck ignores it). Neighbouring frames may share one zero byte.
The deck also writes `0x00` after every log line, so the app sees the line at once and not only with the next frame.

**Opening.** A serial port does not tell the deck reliably that an app is listening, so the host opens the session:
it sends `Ping` with `seq` 1, once per second, until `Hello` arrives. The deck (re)starts its session on every `Envelope`
with `seq` 1, answers with `Hello` (not `Pong`) and discards a half-sent layout. It never sends `Hello` unasked on USB
and ignores an `Envelope` with another `seq` while no session is open. The opening pings use up the host's `seq` 1, so
`HelloAck` carries `seq` 2 on USB and Bluetooth (1 on Wi-Fi).

## Bluetooth
The deck is a GATT peripheral; the same connection carries its HID keyboard. Up to three computers are connected at once (D-074),
each with a session of its own. The data service sits next to the HID service:

| | UUID | Properties |
|---|---|---|
| Service | `321d0001-f23a-4a49-81aa-393886b936f1` | primary, not advertised |
| RX (host -> deck) | `321d0002-f23a-4a49-81aa-393886b936f1` | write, write without response; encrypted and authenticated |
| TX (deck -> host) | `321d0003-f23a-4a49-81aa-393886b936f1` | notify; its CCCD needs an encrypted and authenticated link to write |

**Security** is the pairing (D-037): LE Secure Connections with the 6-digit code from the deck's screen. There is no second
key. Only a computer that is paired with the deck reaches the service.

**Bytes.** RX and TX are two byte streams that carry the frames of the USB section (`0x00 COBS(envelope | CRC-32) 0x00`),
cut into pieces of any size up to ATT MTU - 3. Pieces have no header: the receiver feeds them to the same decoder, and a
lost piece costs the frame it belonged to (two, if it held their boundary): the CRC fails. No log text travels here; bytes that are not a frame are ignored.

**Opening.** As on USB: after it subscribed to TX the host sends `Ping` with `seq` 1 once per second until `Hello`, and every
`Envelope` with `seq` 1 restarts the session. The transport is gone when the connection ends or the host unsubscribes.
No `Hello` within 5 s, or a service that cannot be opened: the app unsubscribes and tries again after 30 s, or at once when
the deck reconnects. A set-up that gets no answer from the system within 10 s is tried again after 5 s: while the user
still types the pairing code the system holds it back. A link that worked and then died while the system kept its connection is retried after 5 s. Writing one
envelope may take up to 15 s (33 KB at the smallest MTU are about 1 700 pieces).

**Finding the deck.** The app never scans and never pairs: the user pairs the deck as a keyboard in the system's settings,
and the system connects it. The app asks the system for connected (macOS) or paired (Windows) devices with the service.
It must not disconnect the system's connection, only let go of its own use of it.

On macOS the app also remembers the decks that answered. While the system does not list one, the app asks for it itself
with a connect request that stays pending until the deck advertises (issue 91: macOS did not reconnect a paired deck that
had been erased and written back). A deck that refuses the subscription then is forgotten, so no pairing dialog comes back.

**Sending.** Both sides wait for room in the Bluetooth stack instead of dropping pieces: the host uses write without response
only while the system says it can take more; the deck queues whole frames and retries a notification that found no buffer.

## Wi-Fi
The host app is a WebSocket server, the deck the client (D-024). One binary message is one packet below.

**Set-up.** The deck learns the network from `WifiConfig`, accepted only over USB or Bluetooth (over Wi-Fi,
or with a key that is not 32 bytes, it gets `Error` `UNEXPECTED_MESSAGE`). The app creates a random
32-byte `link_key` **per deck** and keeps it in the system's secret store (Keychain / DPAPI). Removing a deck in the app
deletes its key, and that deck can no longer connect. The deck reports progress with `WifiStatus`. Neither side ever logs
the password or the key. An empty `ssid` makes the deck forget network and key. The deck keeps both in NVS in plain form:
whoever holds the deck and reads its flash can read them.

**Finding the host.** The app advertises `_deckpult._tcp` over mDNS with TXT `id=<host_id>` and its port. The deck looks
for its `host_id`, then falls back to `WifiConfig.host_address`:`port`. URL path: `/deck`. Retries back off from 1 s to
30 s.

**Who may connect.** The server refuses a request that carries an `Origin` header (a web page in a browser) unless it is
this server's own web deck page, one for any other path, more than 8 unauthenticated connections, and drops a connection that is not authenticated within 5 s.
An unauthenticated link does not exist, for browser decks neither.

**Web deck (D-090, D-091; Mac app only).** The same port hands out the page of `deck-web` to plain `GET` requests, but only
files of that build, and only for a `Host` that is an IP address or a `.local` name (against DNS rebinding). The app shows a
QR code with `http://<host>:<port>/#<device_id>.<link_key in base64url>`. A browser does not send the part after `#`, so the
key does not cross the network; the page keeps it in the browser's storage. From there on it is a deck like any other: the
handshake below, one key per deck, "Forget deck" ends it at once. Limits: the page itself comes over plain HTTP, so somebody
who can change traffic in the network could change the page; and whoever sees the QR code can press this deck's keys.

A web deck reports `usb_hid = false` and `ble = false`, and it is no keyboard. It sends `KeyEvent` for HID tiles and
toggles as well, and the host presses the keys, from the pages it sent itself. Every new link starts with an empty
`LayoutState` (revision 0), so the host sends the pages again and an old page left open never overwrites newer ones.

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

Any malformed, undecryptable, oversized or out-of-order packet ends the connection. An unknown `device_id` is answered with
a normal second message and dropped at its first packet, so nobody can find out which decks are registered. The deck needs no
check of `HelloAck.host_id`: only the right host has the key. The connection counts as authenticated when the first packet decrypts; it must be `Hello`
with the same `device_id`. Only then may it replace an older Wi-Fi link of that deck. There is no forward secrecy: whoever
obtains a link key can read traffic recorded earlier.
