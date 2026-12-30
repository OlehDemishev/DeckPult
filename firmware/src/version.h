// The firmware version, sent in Hello.firmware_version (at most 23 characters, proto/deckpult.options). The one place
// it is written down: the firmware and the simulator include this file.
// D-005 asks for one product version for all parts; the repository has no shared version file yet, so this follows the
// other parts' current "0.0.0" (editor/package.json, tools/virtual-deck/package.json).
#pragma once

#ifndef DECKPULT_FIRMWARE_NUMBER  // scripts/build-firmware.sh sets it
#define DECKPULT_FIRMWARE_NUMBER "0.0.0"
#endif

#if defined(DECKPULT_FW_DEV_KEY) && DECKPULT_FW_DEV_KEY
#define DECKPULT_FIRMWARE_VERSION DECKPULT_FIRMWARE_NUMBER "-dev"  // takes updates signed with a throwaway key (update/fw_keys.h)
#else
#define DECKPULT_FIRMWARE_VERSION DECKPULT_FIRMWARE_NUMBER
#endif
