// "Copy from another deck", second half: what the keys do and which application opens which page. That is kept on the
// computer, not in the layout, so it has to follow the tiles to their new pages.
import type { HostAction, HostActionsConfig, HostStep } from "../bridge/types";
import { cloneJson } from "./doc";
import type { ReflowResult } from "./reflow";

/** The source deck's actions for the pages in `moved`. What belongs to a tile or page that was left out is left out. */
export function copyActions(source: HostActionsConfig, moved: Pick<ReflowResult, "pageIds" | "tileKeys">): HostActionsConfig {
  const bindings: Record<string, HostAction> = {};
  for (const [key, action] of Object.entries(source.bindings)) {
    const to = moved.tileKeys.get(key);
    const next = to ? withPages(action, moved.pageIds) : null;
    if (to && next) bindings[to] = next;
  }
  const appRules = source.appRules.flatMap((rule) => {
    const pageId = moved.pageIds.get(rule.pageId);
    return pageId ? [{ ...cloneJson(rule), pageId }] : [];
  });
  return { format: source.format, bindings, appRules, autoSwitchEnabled: source.autoSwitchEnabled };
}

/** The action with its page numbers changed. Null when it did nothing but open a page that was left out. */
function withPages(action: HostAction, pages: ReadonlyMap<string, string>): HostAction | null {
  const a = cloneJson(action);
  const steps = (list: HostStep[]) =>
    list.flatMap((s): HostStep[] => {
      if (s.type !== "switchPage") return [s];
      const pageId = pages.get(s.pageId);
      return pageId ? [{ ...s, pageId }] : [];
    });
  switch (a.kind) {
    case "switchPage": {
      const pageId = pages.get(a.pageId);
      return pageId ? { ...a, pageId } : null;
    }
    case "multi": {
      const next = steps(a.steps);
      return next.length || !a.steps.length ? { ...a, steps: next } : null;
    }
    case "toggle":
      return { ...a, onSteps: steps(a.onSteps), offSteps: steps(a.offSteps) };
    case "openApp":
    case "openUrl":
    case "shell": {
      if (!a.switchPageId) return a;
      const { switchPageId, ...rest } = a;
      const pageId = pages.get(switchPageId);
      return pageId ? { ...a, switchPageId: pageId } : (rest as HostAction);
    }
    default:
      return a;
  }
}
