// UI texts of the first-party plugins, from ../i18n/*.json like in the apps and the editor. English is the fallback.
import de from "../../i18n/de.json" with { type: "json" };
import en from "../../i18n/en.json" with { type: "json" };
import uk from "../../i18n/uk.json" with { type: "json" };

export type TextKey = keyof typeof en;
export type Translate = (key: TextKey, params?: Record<string, string | number>) => string;

export const CATALOGS: { en: Record<TextKey, string>; [language: string]: Partial<Record<TextKey, string>> } = { en, de, uk };

/** `language` as the app names it ("en", "de", "uk"); anything else means English. */
export function createTranslate(language = "en"): Translate {
  const catalog = Object.hasOwn(CATALOGS, language) ? CATALOGS[language]! : CATALOGS.en;
  return (key, params = {}) =>
    (catalog[key] || CATALOGS.en[key]).replace(/\{(\w+)\}/g, (placeholder, name: string) =>
      params[name] === undefined ? placeholder : String(params[name]),
    );
}

/** What fits into a tile's `valueText` on the deck, in UTF-8 bytes: Cyrillic letters take two. */
export const MAX_VALUE_BYTES = 31;

/** Cuts `text` so that it fits a tile together with `suffix`, which stays whole. The app cuts as well, but only at the end. */
export function fitValue(text: string, suffix = ""): string {
  let room = MAX_VALUE_BYTES - Buffer.byteLength(suffix);
  let fitted = "";
  for (const char of text) {
    room -= Buffer.byteLength(char);
    if (room < 0) break;
    fitted += char;
  }
  return fitted + suffix;
}
