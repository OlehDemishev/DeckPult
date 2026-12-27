// What the web deck (D-090) adds to the virtual deck: keys typed by the host, dials and swipes.
import { create, fromBinary, toBinary } from "@bufbuild/protobuf";
import { describe, expect, it } from "vitest";
import { type Body, EnvelopeSchema, type Page, PageSchema, ProtocolVersion, SwipeAction, SwipeDirection, TileKind, Transport, VirtualDeck } from "../src/index.js";

const board = { id: "web-deck", display: { width: 1133, height: 744, shape: "rect" }, capabilities: { usb_hid: false, ble: false, wifi: true } };
const hotkey = [{ kind: { case: "text" as const, value: "x" } }];

function connected(pages: Page[], hostKeys = true) {
  const deck = new VirtualDeck({ board, hostKeys });
  const sent: Body[] = [];
  const link = deck.openLink(Transport.WIFI, { send: (e) => sent.push(fromBinary(EnvelopeSchema, e).body), close: () => {} });
  let seq = 0;
  const say = (body: Body) => deck.receiveOn(link, toBinary(EnvelopeSchema, create(EnvelopeSchema, { seq: ++seq, body })));
  say({ case: "helloAck", value: { protocolVersion: ProtocolVersion.CURRENT } as never });
  say({ case: "layoutBegin", value: { revision: 1, pageCount: pages.length, layoutId: "l" } as never });
  pages.forEach((page, index) => say({ case: "layoutPage", value: { revision: 1, index, page } as never }));
  say({ case: "layoutCommit", value: { revision: 1 } as never });
  sent.length = 0;
  return { deck, sent, end: () => deck.linkLost(link) };
}

const page = (pageId: string, extra: object = {}) => create(PageSchema, { pageId, ...extra });

describe("web deck", () => {
  it("sends keys of HID tiles, HID toggles and swipes to the host and keeps the toggle's state to it", () => {
    const { deck, sent, end } = connected([
      page("a", {
        tiles: [{ keyId: "k", kind: TileKind.HID, hidActions: hotkey }, { keyId: "t", kind: TileKind.TOGGLE, hidActions: hotkey }],
        swipes: [{ direction: SwipeDirection.UP, action: SwipeAction.HID, hidActions: hotkey }],
      }),
    ]);
    deck.press("k");
    deck.press("t");
    expect(deck.swipe(SwipeDirection.UP)).toBe(true);
    expect(sent.map((b) => (b.case === "keyEvent" ? b.value.keyId : b.case))).toEqual(["k", "k", "t", "t", "swipe_up", "swipe_up"]);
    expect(deck.tile("a", "t")!.on).toBe(false);
    expect(deck.hidLog).toEqual([]);
    end();
  });

  it("types itself without that option", () => {
    const { deck, sent, end } = connected([page("a", { tiles: [{ keyId: "k", kind: TileKind.HID, hidActions: hotkey }] })], false);
    deck.press("k");
    expect(sent).toEqual([]);
    expect(deck.hidLog).toHaveLength(1);
    end();
  });

  it("turns dials and goes through their layers", () => {
    const { deck, sent, end } = connected([page("a", { tiles: [{ keyId: "d", kind: TileKind.ENCODER }] })]);
    deck.turn("d", -2);
    deck.turn("d", 0, true);
    expect(sent.map((b) => b.case === "encoderEvent" && [b.value.delta, b.value.layer, b.value.pressed])).toEqual([[-2, 0, false], [0, 1, true]]);
    expect(deck.tile("a", "d")!.layer).toBe(1);
    end();
  });

  it("swipes through the pages in a circle, and back out of a folder", () => {
    const { deck, end } = connected([
      page("a", { swipes: [{ direction: SwipeDirection.DOWN, action: SwipeAction.OPEN_PAGE, targetPageId: "c" }] }),
      page("b", { swipes: [{ direction: SwipeDirection.LEFT, action: SwipeAction.NONE }] }),
      page("c", { swipes: [{ direction: SwipeDirection.UP, action: SwipeAction.BACK }] }),
    ]);
    deck.swipe(SwipeDirection.RIGHT);
    expect(deck.currentPageId).toBe("c");
    deck.swipe(SwipeDirection.UP); // opened by a swipe, not as a folder: back is the start page
    expect(deck.currentPageId).toBe("a");
    deck.swipe(SwipeDirection.LEFT);
    expect(deck.swipe(SwipeDirection.LEFT)).toBe(false);
    expect(deck.currentPageId).toBe("b");
    deck.swipe(SwipeDirection.RIGHT);
    deck.swipe(SwipeDirection.DOWN);
    deck.swipe(SwipeDirection.UP);
    expect(deck.currentPageId).toBe("a");
    end();
  });

  it("asks for the pages again on every link, and stays on its page", () => {
    const deck = new VirtualDeck({ board, borrowsLayout: true });
    const join = () => {
      const sent: Body[] = [];
      const link = deck.openLink(Transport.WIFI, { send: (e) => sent.push(fromBinary(EnvelopeSchema, e).body), close: () => {} });
      let seq = 0;
      const say = (body: Body) => deck.receiveOn(link, toBinary(EnvelopeSchema, create(EnvelopeSchema, { seq: ++seq, body })));
      say({ case: "helloAck", value: { protocolVersion: ProtocolVersion.CURRENT } as never });
      const revision = () => sent.flatMap((b) => (b.case === "layoutState" ? [b.value.revision] : []));
      const layout = (n: number, ids: string[]) => {
        say({ case: "layoutBegin", value: { revision: n, pageCount: ids.length, layoutId: "l" } as never });
        ids.forEach((id, index) => say({ case: "layoutPage", value: { revision: n, index, page: page(id) } as never }));
        say({ case: "layoutCommit", value: { revision: n } as never });
      };
      return { link, revision, layout };
    };
    const first = join();
    first.layout(6, ["a", "b"]);
    expect(first.revision()).toEqual([0, 6]);
    deck.swipe(SwipeDirection.LEFT);
    deck.linkLost(first.link);
    expect(deck.page("b")).toBeDefined(); // still shown meanwhile

    const second = join();
    expect(second.revision()).toEqual([0]);
    second.layout(7, ["a", "b"]);
    expect(deck.currentPageId).toBe("b");
    second.layout(8, ["a"]);
    expect(deck.currentPageId).toBe("a");
    deck.linkLost(second.link);
  });

  it("does nothing on a swipe with a single page", () => {
    const { deck, end } = connected([page("a")]);
    expect(deck.swipe(SwipeDirection.LEFT)).toBe(false);
    end();
  });
});
