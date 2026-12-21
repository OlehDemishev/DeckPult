// The deck types text as a US keyboard for now: printable ASCII, Enter and Tab. Anything else would come out wrong.

export function isUsTypeable(ch: string): boolean {
  const c = ch.codePointAt(0) ?? 0;
  return (c >= 0x20 && c <= 0x7e) || c === 10 || c === 9;
}

/** The distinct characters of `text` the deck cannot type, in order of appearance. */
export function usAsciiProblems(text: string): string[] {
  const out: string[] = [];
  for (const ch of text) if (!isUsTypeable(ch) && !out.includes(ch)) out.push(ch);
  return out;
}
