import { describe, expect, it } from "vitest";
import { CATALOGS, createTranslator, LOCALES, pickLocale, type Catalogs } from "./i18n";

describe("i18n", () => {
  it("picks the first supported language", () => {
    expect(pickLocale(["fr-FR", "de-AT", "en"])).toBe("de");
    expect(pickLocale(["uk-UA"])).toBe("uk");
    expect(pickLocale(["fr", "es"])).toBe("en");
    expect(pickLocale([])).toBe("en");
  });

  it("translates and substitutes placeholders", () => {
    expect(createTranslator("en")("device.connected", { host: "Mac mini" })).toBe("Connected to Mac mini");
    expect(createTranslator("uk")("device.connected", { host: "Mac mini" })).toContain("Mac mini");
    expect(createTranslator("en")("device.connected")).toBe("Connected to {host}"); // missing param stays visible
  });

  it("falls back to English for missing or empty translations", () => {
    const catalogs: Catalogs = { ...CATALOGS, de: { "app.name": "" }, uk: {} };
    expect(createTranslator("de", catalogs)("app.name")).toBe(CATALOGS.en["app.name"]);
    expect(createTranslator("uk", catalogs)("menu.quit")).toBe(CATALOGS.en["menu.quit"]);
  });

  it("ships the editor strings in every language", () => {
    for (const locale of LOCALES) {
      expect(CATALOGS[locale]["editor.window_title"], locale).toBeTruthy();
    }
  });
});
