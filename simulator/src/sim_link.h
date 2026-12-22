// The firmware's link layer (firmware/src/link) in the simulator: the same link manager, sessions and USB frame codec,
// on fake links that scripts drive (USB through the real frame codec; Bluetooth through the firmware's link_ble.c, as
// pieces of ATT MTU - 3 both ways; Wi-Fi as plain envelopes, the Wi-Fi channel has its own test), or on a real pseudo
// terminal (--pty) that a host app can open like the deck's USB serial port.
#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "deck/deck_core.h"
#include "link/link_session.h"

// `caps`: the board's capabilities (Hello). Call once after the deck exists.
void sim_link_init(deck_t *deck, const char *board_id, uint32_t width, uint32_t height, bool round,
                   const deckpult_v0_Capabilities &caps);
void sim_link_free();

link_id_t sim_link_id(const std::string &name);  // "usb", "ble", "wifi"; throws otherwise
// Bluetooth: up = authenticated and subscribed to TX, down = disconnected or unsubscribed.
void sim_link_up(link_id_t link, uint32_t now_ms);
void sim_link_down(link_id_t link);
void sim_link_ble_reconnect(uint32_t now_ms);                          // down and up before the loop looks
void sim_link_ble_mtu(size_t mtu);                                     // ATT MTU of the Bluetooth connection
void sim_link_ble_busy(int pieces);                                    // TX pieces the stack takes; -1 = any
void sim_link_ble_piece(const std::vector<uint8_t> &piece, uint32_t now_ms);  // raw bytes written to RX
// The host sends one envelope (JSON as in json_proto.h; "seq" absent = the next one on that link).
void sim_link_host(link_id_t link, const nlohmann::json &envelope, uint32_t now_ms);
// Raw bytes arriving on the fake USB port (garbage, log text, half frames).
void sim_link_usb_bytes(const std::vector<uint8_t> &bytes, uint32_t now_ms);
void sim_link_poll(uint32_t now_ms);

// deck_sinks_t.send_key_event; false = no link took it.
bool sim_link_key_event(const deckpult_v0_KeyEvent *event);
bool sim_link_encoder_event(const deckpult_v0_EncoderEvent *event);
bool sim_link_question_answer(const deckpult_v0_QuestionAnswer *answer);

// What the deck sent since the last clear, one line each: "<link> <summary>" (json_proto.h envelope_summary).
const std::vector<std::string> &sim_link_sent();
void sim_link_clear_sent();
// Encoded envelopes the host got on `link` since the last clear (read-back checks).
const std::vector<std::vector<uint8_t>> &sim_link_received(link_id_t link);
std::vector<std::string> sim_link_ready();  // names of READY links, best first
// Everything the deck wrote on the fake USB port decoded cleanly: frames and log lines never interleaved.
bool sim_link_usb_clean();

// Log lines go to the USB port too (as on the ES3C35P and the ESP32-C3), followed by 0x00 (docs/LINK.md).
void sim_link_log_line(const char *line);

// --pty: opens a pseudo terminal, prints its path, and carries frames and log lines on it. Returns false on error.
bool sim_link_open_pty();
void sim_link_pty_poll(uint32_t now_ms);  // reads what the app wrote; call often
