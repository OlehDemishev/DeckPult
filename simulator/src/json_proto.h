// Protobuf JSON (as in tests/protocol-fixtures/json, camelCase fields, enums by name) -> nanopb structs, for the
// host messages the simulator feeds to the deck core. Heap fields are malloc'd, so pb_release() frees them.
#pragma once

#include <nlohmann/json.hpp>

#include "proto/deckpult.pb.h"

// Fills `out` from an Envelope in JSON, e.g. {"layoutPage": {...}} or {"seq": 3, "tileUpdate": {...}}.
// Throws std::runtime_error with the offending field on bad input.
void envelope_from_json(const nlohmann::json &j, deckpult_v0_Envelope *out);
