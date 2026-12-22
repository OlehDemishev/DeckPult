// Public keys whose updates this firmware accepts (docs/FIRMWARE-UPDATE.md, "Signature"). The private halves are never in the
// repository. Two release keys: the one in use and a spare.
#pragma once

#include <stdint.h>

#include "fw_signature.h"

// TODO(first release): Oleh makes the release keys; until then a normal build takes no updates and says so in Hello.
#define FW_RELEASE_KEYS

// Development builds (the *-dev envs) also accept the throwaway key of the computer they were built on
// (scripts/firmware-dev-key.sh). Their version ends in "-dev"; scripts/release-mac.sh never builds them.
#if defined(DECKPULT_FW_DEV_KEY) && DECKPULT_FW_DEV_KEY
#include "fw_dev_key.h"  // FW_DEV_KEY, generated, ignored by git
#else
#define FW_DEV_KEY
#endif

static const uint8_t k_fw_keys[][FW_PUBLIC_KEY_SIZE] = {FW_RELEASE_KEYS FW_DEV_KEY{0}};  // the last one only ends the list
#define FW_KEY_COUNT (sizeof(k_fw_keys) / sizeof(k_fw_keys[0]) - 1)
