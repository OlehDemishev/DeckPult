# Firmware update from the app (D-053, proposed)

Mac app first; Windows only gets the generated protocol code. Built and tested on the computer (steps 1 to 5 below); not yet tried on a
deck.

## Where the firmware comes from

The app brings one update file per board, built from the same commit (one product version, D-005). It downloads nothing, so it works
offline and app and firmware always fit together. If the deck's version is older, the app offers the update; it never starts one by
itself.

## Update file

`<board id>.dpfw`: a header of 192 bytes, then the image that PlatformIO builds (`firmware.bin`). Numbers are little-endian, texts are
padded with zeros.

| Bytes | Content |
|---|---|
| 0–3 | `DPFW` |
| 4–7 | format, 1 |
| 8–11 | size of the image |
| 12–59 | board id |
| 60–83 | firmware version: `1.2.3`, for development builds `1.2.3-dev`. Compared by its three numbers only. |
| 84–115 | SHA-256 of the image |
| 116–127 | zeros |
| 128–191 | signature over bytes 0–127: r and s, 32 bytes each, big-endian |

`scripts/build-firmware.sh` makes the files, `scripts/sign-firmware.py` signs them, and `scripts/release-mac.sh` puts them into the app
(`Contents/Resources/Firmware`).

## Signature

- ECDSA P-256 with SHA-256: mbedTLS on the deck and CryptoKit on the Mac both offer it.
- **The deck checks**, not only the app: first the header's signature, board id and size, before it erases anything; at the end the
  SHA-256 of what is really in its flash. It refuses firmware for another board and versions older than its own. The app checks only that
  its file is whole.
- The deck knows two public keys, the one in use and a spare, so that a lost key can be replaced.
- **Oleh makes and keeps the private release key.** It is never in the repository, in CI or in a log. The release script takes it from
  the Keychain (`DECKPULT_FIRMWARE_KEY` names the item). Without it, the script builds an app without firmware and says so.
- The public release keys belong into `firmware/src/update/fw_keys.h`. As long as there are none, a normal build takes no updates and
  says so in `Capabilities.firmware_update`.
- Development uses a throwaway key that a script makes on each computer, in a folder git ignores. Its public half goes only into builds
  marked `-dev` in their version (`es3c35p-dev`), and the signing script does not sign those with a release key.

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
| Cable pulled, app closed or silent for 30 s during the transfer | The running firmware was not touched and goes on. The next try starts from the beginning. |
| Power lost during the transfer | The deck starts the old firmware. |
| Damaged, unsigned or wrong file | Refused; the old firmware goes on. |
| New firmware crashes, hangs or is reset before it has confirmed itself | The bootloader starts the old firmware. |
| New firmware starts but display, touch, storage or links fail, or it cannot use the stored layout | It does not confirm itself and restarts into the old one. |
| New firmware works but is not wanted | Flash the old one over USB (firmware/README.md). |

The new firmware confirms itself once display, touch, storage and links have started and the main loop has run for 20 seconds. A watchdog
covers that time. It needs no computer for this, so a deck unplugged after that keeps the update. Power lost within those 20 seconds
leads back to the old firmware. Until it has confirmed itself, it must not change the format of stored layouts or settings. While it starts, it
cannot delete or format anything in the deck's storage.

After the restart the app compares the version in `Hello`. It says that the update worked once the deck has been back for 25 seconds, and
says so if the deck went back.

## Trying it in development

`scripts/build-firmware.sh --dev 0.0.2 <folder>` builds the ES3C35P firmware as 0.0.2-dev and signs it with this computer's test key, which
it makes if there is none. A debug build of the app offers what is in `DECKPULT_FIRMWARE_DIR`. The deck must already run an `es3c35p-dev`
build from the same computer. The virtual deck takes updates with `--firmware-key`.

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
