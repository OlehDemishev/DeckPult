// Window management plugin (D-065): halves, thirds, maximize, next display, minimize all, cycle app windows.
// Own cross-platform implementation for macOS and Windows.
import { execFile } from "node:child_process";
import { promisify } from "node:util";
import type { DeckPultPlugin, PluginManifest } from "../../plugin-host/src/sdk.js";

const execFileAsync = promisify(execFile);

export interface ScreenRect {
  x: number;
  y: number;
  width: number;
  height: number;
}

export type WindowLayoutAction =
  | "left_half"
  | "right_half"
  | "left_third"
  | "center_third"
  | "right_third"
  | "maximize";

export type WindowCommand = WindowLayoutAction | "next_display" | "minimize_all" | "cycle_windows";

/** Pure geometry calculation for tiling the active window on a given screen rect. */
export function computeWindowRect(screen: ScreenRect, action: WindowLayoutAction): ScreenRect {
  const { x, y, width, height } = screen;
  switch (action) {
    case "left_half":
      return { x, y, width: Math.floor(width / 2), height };
    case "right_half": {
      const half = Math.floor(width / 2);
      return { x: x + half, y, width: width - half, height };
    }
    case "left_third":
      return { x, y, width: Math.floor(width / 3), height };
    case "center_third": {
      const third = Math.floor(width / 3);
      return { x: x + third, y, width: third, height };
    }
    case "right_third": {
      const twoThirds = Math.floor(width / 3) * 2;
      return { x: x + twoThirds, y, width: width - twoThirds, height };
    }
    case "maximize":
      return { x, y, width, height };
  }
}

export interface WindowDriver {
  apply(command: WindowCommand): Promise<void>;
}

const defaultDriver: WindowDriver = {
  async apply(command) {
    if (process.platform === "darwin") {
      await applyMacOS(command);
    } else if (process.platform === "win32") {
      await applyWindows(command);
    }
  },
};

async function applyMacOS(command: WindowCommand): Promise<void> {
  if (command === "minimize_all") {
    const script =
      'tell application "System Events" to set visible of every process whose visible is true and frontmost is false to false';
    await execFileAsync("/usr/bin/osascript", ["-e", script]);
    return;
  }
  if (command === "cycle_windows") {
    const script = 'tell application "System Events" to keystroke "`" using command down';
    await execFileAsync("/usr/bin/osascript", ["-e", script]);
    return;
  }
  if (command === "next_display") {
    const script = `
use framework "AppKit"
set screens to current application's NSScreen's screens()
if (count of screens) < 2 then return
tell application "System Events"
  set frontApp to first application process whose frontmost is true
  tell front window of frontApp
    set {wx, wy} to position
    set {ww, wh} to size
  end tell
end tell
set idx to 1
repeat with i from 1 to (count of screens)
  set f to item i of screens's visibleFrame()
  set sx to (item 1 of item 1 of f) as integer
  set sw to (item 1 of item 2 of f) as integer
  if wx >= sx and wx < sx + sw then
    set idx to i
    exit repeat
  end if
end repeat
set nextIdx to (idx mod (count of screens)) + 1
set nf to item nextIdx of screens's visibleFrame()
set nx to (item 1 of item 1 of nf) as integer
set nw to (item 1 of item 2 of nf) as integer
set nh to (item 2 of item 2 of nf) as integer
tell application "System Events"
  set frontApp to first application process whose frontmost is true
  tell front window of frontApp
    set position to {nx, 25}
    set size to {nw, nh}
  end tell
end tell`;
    await execFileAsync("/usr/bin/osascript", ["-e", script]);
    return;
  }

  // Read main screen visible bounds via Finder/AppKit and resize frontmost window via System Events.
  const boundsScript = 'tell application "Finder" to get bounds of window of desktop';
  const { stdout } = await execFileAsync("/usr/bin/osascript", ["-e", boundsScript]);
  const nums = stdout.trim().split(",").map((s) => Number(s.trim()));
  const screen: ScreenRect =
    nums.length === 4 && nums.every(Number.isFinite)
      ? { x: nums[0]!, y: nums[1]! + 25, width: nums[2]! - nums[0]!, height: Math.max(200, nums[3]! - nums[1]! - 25) }
      : { x: 0, y: 25, width: 1440, height: 875 };

  const rect = computeWindowRect(screen, command);
  const moveScript = `tell application "System Events"
  set frontApp to first application process whose frontmost is true
  tell front window of frontApp
    set position to {${rect.x}, ${rect.y}}
    set size to {${rect.width}, ${rect.height}}
  end tell
end tell`;
  await execFileAsync("/usr/bin/osascript", ["-e", moveScript]);
}

async function applyWindows(command: WindowCommand): Promise<void> {
  if (command === "minimize_all") {
    await execFileAsync("powershell.exe", ["-NoProfile", "-Command", "(New-Object -ComObject Shell.Application).MinimizeAll()"]);
    return;
  }
  if (command === "cycle_windows") {
    await execFileAsync("powershell.exe", [
      "-NoProfile",
      "-Command",
      "Add-Type -AssemblyName System.Windows.Forms; [System.Windows.Forms.SendKeys]::SendWait('%{ESC}')",
    ]);
    return;
  }
  const ps = `
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr hWnd, int X, int Y, int nWidth, int nHeight, bool bRepaint);
}
"@
$h = [Win]::GetForegroundWindow()
$screens = [System.Windows.Forms.Screen]::AllScreens
$cur = [System.Windows.Forms.Screen]::FromHandle($h)
${
  command === "next_display"
    ? `$idx = [Array]::IndexOf($screens, $cur); $target = $screens[($idx + 1) % $screens.Length].WorkingArea; [Win]::ShowWindow($h, 9); [Win]::MoveWindow($h, $target.X, $target.Y, $target.Width, $target.Height, $true)`
    : `$a = $cur.WorkingArea; [Win]::ShowWindow($h, 9);` +
      (command === "maximize"
        ? `[Win]::ShowWindow($h, 3)`
        : command === "left_half"
          ? `[Win]::MoveWindow($h, $a.X, $a.Y, [int]($a.Width/2), $a.Height, $true)`
          : command === "right_half"
            ? `[Win]::MoveWindow($h, $a.X + [int]($a.Width/2), $a.Y, [int]($a.Width/2), $a.Height, $true)`
            : command === "left_third"
              ? `[Win]::MoveWindow($h, $a.X, $a.Y, [int]($a.Width/3), $a.Height, $true)`
              : command === "center_third"
                ? `[Win]::MoveWindow($h, $a.X + [int]($a.Width/3), $a.Y, [int]($a.Width/3), $a.Height, $true)`
                : `[Win]::MoveWindow($h, $a.X + [int]($a.Width*2/3), $a.Y, [int]($a.Width/3), $a.Height, $true)`)
}`;
  await execFileAsync("powershell.exe", ["-NoProfile", "-Command", ps]);
}

export const WINDOW_MANAGEMENT_MANIFEST: PluginManifest = {
  id: "window-management",
  name: "plugin.window-management.name",
  version: "0.5.0",
  description: "plugin.window-management.desc",
  actions: [
    { id: "left_half", name: "plugin.window-management.action.left_half.name", description: "plugin.window-management.action.left_half.desc", params: [] },
    { id: "right_half", name: "plugin.window-management.action.right_half.name", description: "plugin.window-management.action.right_half.desc", params: [] },
    { id: "left_third", name: "plugin.window-management.action.left_third.name", description: "plugin.window-management.action.left_third.desc", params: [] },
    { id: "center_third", name: "plugin.window-management.action.center_third.name", description: "plugin.window-management.action.center_third.desc", params: [] },
    { id: "right_third", name: "plugin.window-management.action.right_third.name", description: "plugin.window-management.action.right_third.desc", params: [] },
    { id: "maximize", name: "plugin.window-management.action.maximize.name", description: "plugin.window-management.action.maximize.desc", params: [] },
    { id: "next_display", name: "plugin.window-management.action.next_display.name", description: "plugin.window-management.action.next_display.desc", params: [] },
    { id: "minimize_all", name: "plugin.window-management.action.minimize_all.name", description: "plugin.window-management.action.minimize_all.desc", params: [] },
    { id: "cycle_windows", name: "plugin.window-management.action.cycle_windows.name", description: "plugin.window-management.action.cycle_windows.desc", params: [] },
  ],
  settings: [],
};

const VALID_COMMANDS = new Set<string>([
  "left_half",
  "right_half",
  "left_third",
  "center_third",
  "right_third",
  "maximize",
  "next_display",
  "minimize_all",
  "cycle_windows",
]);

export function createWindowManagementPlugin(driver: WindowDriver = defaultDriver): DeckPultPlugin {
  return {
    manifest: WINDOW_MANAGEMENT_MANIFEST,
    async onKeyDown(_ctx, ev) {
      if (VALID_COMMANDS.has(ev.actionId)) {
        await driver.apply(ev.actionId as WindowCommand);
      }
    },
  };
}
