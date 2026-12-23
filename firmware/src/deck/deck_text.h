// The texts of the firmware's own screens (pairing, update, hints) in the deck's language. The computer names the
// language in SettingsUpdate; until then, and for one the firmware does not have, they are English.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void deck_text_set_language(const char *language);  // "en", "de", "uk"
const char *deck_text(unsigned index);              // use the DECK_STR_* names of deck_strings.h

#ifdef __cplusplus
}
#endif
