# Claude's questions on the deck (design, not built yet)

At the end of a turn the Claude desktop app can show one question with one or two answer buttons. The deck shows it too.
Oleh approved the look on 2026-12-22, passed on by the orchestrator session. Pictures: `.claude/mockups/claude-question-2026-12-22/` on Oleh's Mac.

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
A third panel in `deck_ui.c` beside weather and pages, with the status bar and side strips of a grid page. Swipes do nothing on it.
Keys act on release and are dead after an answer until the next `question`. A lost link closes it.

## Plugin and app
- The hook for `PostToolUse` has no matcher, so `mcp__ccd_turn__wrap_up` should arrive with `ask` and `actions` (not tried yet). The
  question counts from `Stop` on and goes with the session's next `UserPromptSubmit`, `SessionEnd` or tool call. `Stop` and
  `SessionEnd` both post to `/hook/stop`: tell them apart by `hook_event_name`.
- The plugin sends the open questions to the app only if `registered` names the feature. The app picks the question of the session in
  view, else the oldest.
- Finding the session in view, opening a session and pressing a button sit behind one Swift protocol with a stand-in for tests.
  Without a real implementation the app does not announce the feature.

## Open
- Accessibility mode in the running Claude app: Oleh has not decided. Do not switch it on.
- Hook `session_id` = `cliSessionId` in Claude's own session files, beside the `local_` id. That format is undocumented.
- Whether `claude://claude.ai/epitaxy/local_<id>` selects the session is not tried.
- Flashing both decks and installing the app: at the end, only on Oleh's yes.
