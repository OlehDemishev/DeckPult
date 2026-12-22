# Firmware update from the app (D-053, proposed)

Mac app first; Windows only gets the generated protocol code. Nothing here is built yet.

## Where the firmware comes from

The app brings one update file per board, built from the same commit (one product version, D-005). It downloads nothing, so it works
offline and app and firmware always fit together. If the deck's version is older, the app offers the update; it never starts one by
itself.

An update file is a header followed by the image that PlatformIO builds. The header holds board id, firmware version, image size and the
image's SHA-256, and is signed.

## Signature

- ECDSA P-256 with SHA-256: mbedTLS on the deck and CryptoKit on the Mac both offer it.
- **The deck checks**, not only the app: first the header's signature, board id and size, before it erases anything; at the end the
  SHA-256 of what is really in its flash. It refuses firmware for another board and versions older than its own.
- The deck knows two public keys, the one in use and a spare, so that a lost key can be replaced.
- **Oleh makes and keeps the private release key.** It is never in the repository, in CI or in a log. The release script takes it from
  the Keychain and stops without it.
- Development uses a throwaway key that a script makes on each computer, in a folder git ignores. Its public half goes only into builds
  marked `-dev` in their version; a release build refuses to include it.

What this does not protect: whoever holds the deck and a cable can still write any firmware with esptool. Only secure boot would stop
that. It burns eFuses, cannot be undone, and is not planned.

## Transfer

USB link only at first: 2 MB would take long over Bluetooth, and a cable also powers the deck. Pieces of 4 KB, each confirmed before the
next. The deck shows the progress and takes no presses meanwhile.

New messages: `FirmwareBegin` (the signed header), `FirmwareChunk` (offset, data), `FirmwareFinish`, and `FirmwareStatus` from the deck
(state, bytes written, reason of a refusal). `Capabilities.firmware_update` tells the app that a deck can do this. All are additions, so
`PROTOCOL_VERSION` stays 1. They are also allowed when the protocol versions differ, which is when an update is needed most.

## When something goes wrong

All boards have two firmware slots, and the ESP32 core we build with has the bootloader's return to the previous one switched on.

| What happens | Result |
|---|---|
| Cable pulled or app closed during the transfer | The running firmware was not touched and goes on. The next try starts from the beginning. |
| Power lost during the transfer | The deck starts the old firmware. |
| Damaged, unsigned or wrong file | Refused; the old firmware goes on. |
| New firmware crashes, hangs or is reset before it has confirmed itself | The bootloader starts the old firmware. |
| New firmware starts but display, touch or storage fails | It does not confirm itself and restarts into the old one. |
| New firmware works but is not wanted | Flash the old one over USB (firmware/README.md). |

The new firmware confirms itself once display, touch, storage and links have started and the main loop has run for 20 seconds. A watchdog
covers that time. It needs no computer for this, so a deck unplugged after that keeps the update. Power lost within those 20 seconds
leads back to the old firmware. Until it has confirmed itself, it must not change the format of stored layouts or settings.

After the restart the app compares the version in `Hello` and says whether the update worked or the deck went back.

## Steps

1. Protocol messages, fixtures in C, Swift and C#.
2. Header, signature and update logic in plain C, tested on the computer: wrong key, wrong board, damaged image, older version, lost link
   at every point.
3. The deck's flash, confirmation and watchdog; the update screen, in the simulator for all three boards.
4. Mac app: offer, progress, result; the virtual deck plays the deck.
5. Signing script and release script.
6. 🔧 On the ES3C35P: a deck needs a firmware with this function once over esptool. Before that, a full copy of its flash and a tried way
   back. Then a good update, a cable pulled midway, and a firmware that crashes on purpose. The PR stays open until Oleh has seen this
   work.
