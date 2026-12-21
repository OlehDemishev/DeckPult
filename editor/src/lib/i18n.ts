// UI strings from ../i18n/*.json. English is the source and the fallback for missing or empty translations.
import en from "../../../i18n/en.json";
import de from "../../../i18n/de.json";
import uk from "../../../i18n/uk.json";

export type MessageKey = keyof typeof en;
export type Locale = "en" | "de" | "uk";
export type Params = Record<string, string | number>;

export interface Catalogs {
  en: Record<MessageKey, string>;
  de: Partial<Record<string, string>>;
  uk: Partial<Record<string, string>>;
}

export const CATALOGS: Catalogs = { en, de, uk };
export const isMessageKey = (text: string): text is MessageKey => Object.hasOwn(en, text);

export const LOCALES: readonly Locale[] = ["en", "de", "uk"];

/** First supported language of e.g. navigator.languages ("de-AT" -> "de"); English otherwise. */
export function pickLocale(preferred: readonly string[]): Locale {
  for (const tag of preferred) {
    const base = tag.toLowerCase().split("-")[0];
    const match = LOCALES.find((l) => l === base);
    if (match) return match;
  }
  return "en";
}

/** Returns t(key, params): looks the key up, falls back to English and replaces {name} placeholders. */
export function createTranslator(locale: Locale, catalogs: Catalogs = CATALOGS) {
  return (key: MessageKey, params: Params = {}): string => {
    const text = catalogs[locale][key] || catalogs.en[key];
    return text.replace(/\{(\w+)\}/g, (placeholder, name: string) =>
      params[name] === undefined ? placeholder : String(params[name]),
    );
  };
}
