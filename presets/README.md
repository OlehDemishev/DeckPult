# presets/

Bundled starter packs and gallery format (D-068). Each `.json` file is a self-contained preset that works over HID on any
Tier 1 board and automatically reflows to the target deck's screen size and orientation in the editor.

## Categories

### Content Creators (`creator`)
- `creator-video-editing.json` — DaVinci Resolve / Premiere Pro / Final Cut timeline, cutting, markers, audio & export.
- `creator-streaming-obs.json` — OBS Studio live control (`F13`–`F21` global hotkeys that never collide with OS shortcuts) + audio/media folder.
- `creator-photo-design.json` — Figma / Photoshop / Lightroom tools, zoom, layers & export.
- `creator-audio-podcast.json` — DAW / podcast recording, transport, markers, splits & monitoring.

### Other Professions (`professions`)
- `prof-developer.json` — VS Code / JetBrains IDE shortcuts + Git & Terminal command folder.
- `prof-ai-workflow.json` — Claude Code & AI sessions (confirm, interrupt, `/compact`, `/diff`, `/clear`, clipboard & screenshots).
- `prof-office-meetings.json` — Video calls (Zoom / Meet / Teams) & everyday office editing.
- `prof-system-media.json` — Everyday OS shortcuts, clipboard, screenshots and media playback.
- `prof-window-management.json` — halves and thirds, maximize, next display, cycle and minimize windows (the window plugin). Needs the computer.

### Home (`home`)
- `home-smart.json` — devices of any brand: a tile per device, all lamps off, and a page per device with what it can do. Needs the computer.

## Preset file format

```json
{
  "presetVersion": 1,
  "id": "creator-video-editing",
  "category": "creator",
  "apps": ["DaVinci Resolve", "Premiere Pro", "Final Cut"],
  "adaptPrimaryModifier": true,
  "layout": {
    "format": 1,
    "startPageId": "timeline",
    "pages": [ ... ]
  }
}
```

- `layout` is a standard DeckPult `LayoutDoc` (`docs/EDITOR.md`, canonical proto3 JSON).
- When `adaptPrimaryModifier` is `true`, the editor remaps the primary shortcut modifier (`gui` / Cmd on macOS ↔ `ctrl` on Windows) for standard shortcuts while keeping terminal interrupts and function keys intact.
- `bindings` (optional) says what tiles do on the computer: host actions (`docs/EDITOR.md`) by `keyId`, which must be unique in the pack.
  A plugin parameter `deviceId` of `$lamp1`, `$lamp2`… stands for the user's lamps; a label `Lamp 1` becomes the lamp's name. A page whose tiles use `$lamp` is made once per lamp, key ids and page id numbered. Tiles for
  lamps the user does not have are left out.
- Community presets for the GitHub gallery follow the exact same JSON schema.
