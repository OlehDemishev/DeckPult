# Claude's questions on the deck (D-071)

Built: protocol, firmware, virtual deck, plugin and Mac app. Off until the user turns on "Show Claude's questions on the deck"
(Settings > General) and restarts DeckPult: only then does the app announce the feature and look at Claude's window.

## Other agents (2027-01-02)
One model for all: the plugin turns each agent's hooks into the shape of Claude Code's (`plugins/claude-code/agents.ts`),
the same queue answers permission requests with the Confirm, Cancel and Stop keys, and the same question panel shows
questions. The other agents' names stand before the project ("Codex · garden"); Claude's show the project, as before. Hooks are pasted from the editor's Plugins
dialog; DeckPult writes into no agent's settings.

| Agent | Permission request | Question | Checked how |
|---|---|---|---|
| Claude (app and Code) | shown, answered | end-of-turn box: answered on the Mac (switch below), shown on Windows. `AskUserQuestion`: shown | tests; the permission path and the Mac box live earlier |
| Codex | shown, answered (no `interrupt`, Codex would fail closed) | none: its hooks have no event for the model's questions | Codex's hook documentation and tests; **not run live** |
| Antigravity | not shown: no hook fires for its permission prompt, only before every tool call | `ask_question`: shown | payload from a real `agy` 1.6.7 run in a temporary folder, then tests; **not seen on a deck** |

A shown question has one key, which opens the agent's app (a session in a terminal is not found this way). It leaves when
the tool has run, the turn ends, the session ends, or after 10 minutes. Gemini CLI is not covered: Google refuses its
sign-in for personal accounts, so "Gemini" here means Antigravity.

## What the user sees
- The session with the question is in view in Claude: project, question and its answer keys (the first green, the second grey).
- Another session: the question and one key, "Open session". The answer keys come once that session is proven to be in view.
- The deck never leaves its page for a question. The Claude status tile turns orange with a count; pressing it opens the question.
  It opens by itself only on the Claude page and the requests page. A waiting permission request (D-069) goes first.
- An answer counts as the user's own: one second of guard against double taps, never an answer without a press. If the right
  session cannot be proven, nothing is pressed and the deck says so.

## Protocol (additions only; approved by the orchestrator)
- `Capabilities.questions = 7`: an app sends questions only to a deck that has it.
- `Envelope.question = 45`, host -> device: id (empty = close), title, source, text (up to 255 bytes), up to 2 answers, labels for
  open, next and back, `show`, and the ids of the pages on which it opens by itself. The deck does not report swipes, so the deck
  has to decide this, not the app. All texts come from the app. A pointer field in nanopb, so that the envelope does not grow.
- `Envelope.question_answer = 24`, device -> host: id and FIRST, SECOND, OPEN, NEXT or CLOSE.

## Firmware
A third panel in `deck_ui.c` beside weather and pages, with the status bar and side strips of a grid page. Swipes do nothing on
it. Keys act on release. They ignore the first second after the question changed, and rest (dimmed) after an answer until the next
`question`. A wide screen has a key for the next question; on a 3:2 one the question itself leads there (arrow). Upright and round
screens stack the parts. The question goes when no computer is linked. Lengths: `proto/deckpult.options`.
The deck's fonts have no letter "ё" and no symbols: the app replaces or drops them.

## Plugin and app
- `plugins/claude-code/questions.ts`: the hook for `PostToolUse` has no matcher, so `mcp__ccd_turn__wrap_up` should arrive with
  `ask` and `actions` (not tried yet). The question counts from `Stop` on and goes with the session's next prompt, tool call or
  `SessionEnd`. `Stop` and `SessionEnd` both post to `/hook/stop`: `hook_event_name` tells them apart. While a permission request
  waits, the plugin reports no questions.
- Messages: `questions` and `openQuestion`, only to an app whose `registered` lists the feature `questions` (docs/PLUGINS.md).
- `DeckQuestions` (Mac app) picks the question per deck: the one chosen with "next", else that of the session in view, else the
  oldest. It opens by itself on pages with Claude's Confirm key and on the page a per-app rule opens for Claude's app.
- `ClaudeWindow` is the only part that knows Claude's window: session in view, open a session, press a button. `press` checks the
  session and the box right before pressing. If it throws, or the session has not gone on 6 seconds later, the deck shows "Not sent".

## Trial with the real Claude app (2026-12-22, allowed by Oleh)
Claude's window was read through macOS accessibility after setting `AXManualAccessibility` on the app; nothing was stored.
- Session in view: the web area's address ends in `local_<id>`. Also readable with Claude's window behind another app.
- `claude://claude.ai/epitaxy/local_<id>` opens the session: in view after 267 ms.
- Question box: a static text equal to `ask`; a near ancestor holds buttons named like the answers' labels. `AXPress` on the first
  button of a test question answered it, and the box was gone at once.
- Reading the whole window (about 800 elements) took 30-50 ms.
- Load: CPU 9-14 % instead of 4-8 %, a short peak of 131 % after switching the session; memory the same (1.6-1.7 GB).
- Setting the attribute to false switches the mode off (15 elements left, no address). The attribute itself always reads false.
- The hook runs after every wrap-up call (65 of 65). A stand-in tool of the same name and
  fields, run by Claude Code itself, showed that the hook's `tool_input` holds `recap`, `ask` and `actions` (`label` or `action`).
- Not tried with Claude: a window on another desktop or minimised; a long chat. With a small web page in Claude's place the finished
  code pressed the right button in a page of 1500 paragraphs and in a minimised window, and nothing for another question.

## Claude's window (`ClaudeAppWindow`, `ClaudeBox`, `ClaudeSessions`)
- **Mode on only while a question waits** and a deck can show it; off 5 seconds after the last one, and at once when DeckPult quits.
- **After a crash:** `claude-accessibility.json` in the data folder names the Claude process (pid, start time) whose mode is on by
  us, written before switching on. The next start of DeckPult switches it off. Until then, or until Claude restarts, it stays on.
- **Others' use:** if Claude describes its page before we ask, somebody else has the mode on: it is left alone. With VoiceOver on we
  do not switch it off. A tool that asks for the mode while ours is on cannot be noticed; it loses the mode when we finish.
- **Press:** the front window shows exactly one session, that session's file names the question's Claude Code session, an element's
  whole text is the question, and right after it come all its answers, each once. Session and button are read again right before
  the press. Anything else: nothing is pressed and the deck says "Not sent".
- **Claude's own buttons** (`merge`, `commit`, ...) come without a label. `ClaudeBox.ownButtons` has the names of Claude's English
  and German texts (read from the app; it has no Russian or Ukrainian ones). In another language, or after a rename: "Not sent".
- **Privacy:** the page is read only for a press, held in memory for that moment, never logged. Watching reads only the address.

## Open
- Oleh allowed the mode for a trial only (done, off again). Whether DeckPult may switch it on by itself is not decided: keep the
  setting off.
- The first trial of the finished code with the real Claude app, and on a deck.
- The Claude tile turns orange only where the plugin's Status tile is: Oleh's main page has none yet.
- Hook `session_id` = `cliSessionId` in Claude's own session files, beside the `local_` id. That format is undocumented.
- Flashing both decks and installing the app: at the end, only on Oleh's yes.
