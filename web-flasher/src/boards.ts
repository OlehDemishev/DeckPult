// What scripts/build-board-images.sh writes next to the page: firmware/boards.json and one image per board. The same
// files the Mac app brings (BoardFlasher.swift).

export interface Board {
  id: string;
  name: string;
  /** As esptool names it: "esp32s3". */
  chip: string;
  flash_mb: number;
  file: string;
  sha256: string;
}

const FOLDER = "firmware/";

export async function loadBoards(get: typeof fetch = fetch): Promise<Board[]> {
  const answer = await get(`${FOLDER}boards.json`, { cache: "no-cache" });
  if (!answer.ok) throw new Error(`boards.json: ${answer.status}`);
  return (await answer.json()) as Board[];
}

/** The whole image; throws if it is not the one boards.json describes. */
export async function loadImage(board: Board, get: typeof fetch = fetch): Promise<Uint8Array> {
  // The checksum in the address: a browser must not mix an old image with a new list.
  const answer = await get(`${FOLDER}${board.file}?${board.sha256.slice(0, 12)}`);
  if (!answer.ok) throw new Error(`${board.file}: ${answer.status}`);
  const image = new Uint8Array(await answer.arrayBuffer());
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", image));
  const hex = Array.from(digest, (byte) => byte.toString(16).padStart(2, "0")).join("");
  if (hex !== board.sha256) throw new Error(`${board.file}: wrong checksum`);
  return image;
}
