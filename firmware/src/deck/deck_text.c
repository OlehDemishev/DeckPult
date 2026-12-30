#include "deck_text.h"

#include <string.h>

#define DECK_TEXT_TABLE
#include "deck_strings.h"  // generated from i18n/*.json by firmware/scripts/gen_strings.py

static unsigned s_language;  // index in k_languages; 0 is English

void deck_text_set_language(const char *language) {
    s_language = 0;
    for (unsigned i = 0; i < sizeof(k_languages) / sizeof(k_languages[0]); i++) {
        if (strcmp(k_languages[i].language, language) == 0) s_language = i;
    }
}

const char *deck_text(unsigned index) { return index < DECK_TEXT_COUNT ? k_languages[s_language].texts[index] : ""; }
