// What Windows tells only through its own interfaces: one PowerShell stays open and answers, so that a look every three
// seconds does not start a program. It is sent fixed words and numbers, never text from a deck or a layout.
import { spawn, type ChildProcessWithoutNullStreams } from "node:child_process";
import { createInterface } from "node:readline";

/** The helper: reads one request per line, answers one line of JSON. Runs on Windows' own PowerShell 5.1. */
export const HELPER = String.raw`
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
[Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IVolume {
  int a(); int b(); int c(); int d();
  int SetLevel(float level, ref Guid context); int e();
  int GetLevel(out float level); int f(); int g(); int h(); int i();
  int SetMute([MarshalAs(UnmanagedType.Bool)] bool mute, ref Guid context);
  int GetMute([MarshalAs(UnmanagedType.Bool)] out bool mute);
}
[Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IDevice { int Activate(ref Guid id, int context, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
[Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IDevices { int a(); int Default(int flow, int role, out IDevice device); }
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class Enumerator { }
public static class Sound {
  static IVolume Of(int flow) {
    IDevice device; object o; var id = typeof(IVolume).GUID;
    Marshal.ThrowExceptionForHR(((IDevices)new Enumerator()).Default(flow, 1, out device));
    Marshal.ThrowExceptionForHR(device.Activate(ref id, 23, IntPtr.Zero, out o));
    return (IVolume)o;
  }
  public static int Level(int flow) { float l; Marshal.ThrowExceptionForHR(Of(flow).GetLevel(out l)); return (int)Math.Round(l * 100); }
  public static bool Muted(int flow) { bool m; Marshal.ThrowExceptionForHR(Of(flow).GetMute(out m)); return m; }
  public static void Set(int flow, int level, bool mute) {
    var none = Guid.Empty;
    if (level >= 0) Marshal.ThrowExceptionForHR(Of(flow).SetLevel(level / 100f, ref none));
    Marshal.ThrowExceptionForHR(Of(flow).SetMute(mute, ref none));
  }
}
public static class Keys {
  [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);
  public static void Press(byte key) { keybd_event(key, 0, 1, IntPtr.Zero); keybd_event(key, 0, 3, IntPtr.Zero); }
}
'@
$script:before = @{}
$script:at = [DateTime]::MinValue

function Sum($items, $property) { [double](($items | Measure-Object -Property $property -Sum).Sum) }

function Busiest {
  $now = [DateTime]::UtcNow
  $seconds = ($now - $script:at).TotalSeconds
  $times = @{}; $best = $null; $share = 0
  foreach ($p in Get-Process) {
    if ($p.Id -eq 0 -or $p.Id -eq $PID -or $null -eq $p.CPU) { continue }
    $times[$p.Id] = $p.CPU
    if ($script:before.ContainsKey($p.Id)) {
      $used = ($p.CPU - $script:before[$p.Id]) / $seconds * 100
      if ($used -gt $share) { $share = $used; $best = $p }
    }
  }
  $script:before = $times; $script:at = $now
  if ($null -eq $best) { return $null }
  $name = $best.Description
  if ([string]::IsNullOrWhiteSpace($name)) { $name = $best.ProcessName }
  @{ name = $name; percent = [int][Math]::Round($share) }
}

function Playing {
  Add-Type -AssemblyName System.Runtime.WindowsRuntime
  $manager = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager, Windows.Media.Control, ContentType = WindowsRuntime]
  $asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -like 'IAsyncOperation*' } | Select-Object -First 1
  function Wait($operation, $type) {
    $task = $asTask.MakeGenericMethod($type).Invoke($null, @($operation))
    if (-not $task.Wait(2000)) { throw 'no answer' }
    $task.Result
  }
  $session = (Wait ($manager::RequestAsync()) $manager).GetCurrentSession()
  if ($null -eq $session -or $session.GetPlaybackInfo().PlaybackStatus -ne 'Playing') { return '' }
  (Wait ($session.TryGetMediaPropertiesAsync()) ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionMediaProperties, Windows.Media.Control, ContentType = WindowsRuntime])).Title
}

while ($null -ne ($line = [Console]::In.ReadLine())) {
  $words = $line.Split(' ')
  try {
    $value = switch ($words[0]) {
      'volume' { @{ percent = [Sound]::Level(0); muted = [Sound]::Muted(0) } }
      'setvolume' { [Sound]::Set(0, [int]$words[1], $words[2] -eq '1'); @{ percent = [Sound]::Level(0); muted = [Sound]::Muted(0) } }
      'mic' { [Sound]::Muted(1) }
      'setmic' { [Sound]::Set(1, -1, $words[1] -eq '1'); $true }
      'swap' { (Sum (Get-CimInstance Win32_PageFileUsage) 'CurrentUsage') * 1MB }
      'gpu' {
        # One figure per program and engine; the busiest engine is what Task Manager shows.
        $engines = Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUEngine |
          Group-Object { $_.Name -replace '^pid_\d+_', '' }
        [int][Math]::Min(100, (($engines | ForEach-Object { Sum $_.Group 'UtilizationPercentage' }) | Measure-Object -Maximum).Maximum)
      }
      'net' {
        $cards = Get-CimInstance Win32_PerfRawData_Tcpip_NetworkInterface
        @{ received = (Sum $cards 'BytesReceivedPersec'); sent = (Sum $cards 'BytesSentPersec') }
      }
      'top' { Busiest }
      'playing' { Playing }
      'key' { [Keys]::Press([byte]$words[1]); $true }
    }
    $answer = @{ ok = $true; value = $value }
  } catch {
    $answer = @{ ok = $false; error = $_.Exception.Message }
  }
  [Console]::Out.WriteLine((ConvertTo-Json $answer -Compress -Depth 4))
}
`;

/** VK_MEDIA_PLAY_PAUSE, _NEXT_TRACK, _PREV_TRACK: Windows hands them to the player that announced itself last. */
export const MEDIA_KEYS = { play_pause: 0xb3, next: 0xb0, prev: 0xb1 } as const;

/** One line in, one line out, in order. */
export type Ask = (request: string) => Promise<unknown>;

export function powershell(
  start: () => ChildProcessWithoutNullStreams = () =>
    spawn("powershell.exe", ["-NoProfile", "-NonInteractive", "-EncodedCommand", Buffer.from(HELPER, "utf16le").toString("base64")], { windowsHide: true }),
  timeoutMs = 20_000,
): Ask & { stop(): void } {
  let child: ChildProcessWithoutNullStreams | null = null;
  const waiting: { resolve: (line: string) => void; reject: (e: Error) => void }[] = [];

  function end(reason: string) {
    child?.kill();
    child = null;
    for (const w of waiting.splice(0)) w.reject(new Error(reason));
  }

  function running(): ChildProcessWithoutNullStreams {
    if (child) return child;
    const started = start();
    child = started;
    createInterface({ input: started.stdout }).on("line", (line) => {
      // Anything else PowerShell may print is not an answer.
      if (child === started && line.startsWith("{")) waiting.shift()?.resolve(line);
    });
    started.stderr.resume();
    started.stdin.on("error", () => {});
    started.on("error", () => child === started && end("PowerShell cannot start"));
    started.on("exit", () => child === started && end("PowerShell ended"));
    return started;
  }

  const ask = (request: string) =>
    new Promise<unknown>((resolve, reject) => {
      const stdin = running().stdin;
      // A helper that does not answer is replaced with the next request.
      const timer = setTimeout(() => end("PowerShell does not answer"), timeoutMs);
      waiting.push({
        resolve: (line) => {
          clearTimeout(timer);
          try {
            const answer = JSON.parse(line) as { ok: boolean; value?: unknown; error?: string };
            if (answer.ok) resolve(answer.value);
            else reject(new Error(answer.error));
          } catch (e) {
            reject(e as Error);
          }
        },
        reject: (e) => {
          clearTimeout(timer);
          reject(e);
        },
      });
      stdin.write(`${request}\n`);
    });
  return Object.assign(ask, { stop: () => end("stopped") });
}

type Level = { percent: number; muted: boolean };

/** The parts of the plugin's driver that only Windows itself can answer. */
export function windowsDriver(ask: Ask) {
  const number = async (request: string) => {
    const value = await ask(request);
    return typeof value === "number" ? value : null;
  };
  return {
    getVolume: async () => (await ask("volume")) as Level,
    setVolume: async (percent: number, muted = false) =>
      (await ask(`setvolume ${Math.max(0, Math.min(100, Math.round(percent)))} ${muted ? 1 : 0}`)) as Level,
    /** Null where there is no microphone. */
    getMicMuted: async () => {
      try {
        const muted = await ask("mic");
        return typeof muted === "boolean" ? muted : null;
      } catch {
        return null;
      }
    },
    setMicMuted: async (muted: boolean) => {
      await ask(`setmic ${muted ? 1 : 0}`);
    },
    swapBytes: () => number("swap"),
    gpuPercent: () => number("gpu"),
    networkBytes: async () => (await ask("net")) as { received: number; sent: number } | null,
    topApp: async () => {
      const app = (await ask("top")) as { name: string; percent: number } | null;
      return app ? { name: [...app.name].slice(0, 20).join(""), percent: app.percent } : null;
    },
    nowPlaying: async () => {
      try {
        const title = await ask("playing");
        return typeof title === "string" ? title : "";
      } catch {
        return ""; // a player that quit in between
      }
    },
    mediaControl: async (action: keyof typeof MEDIA_KEYS) => {
      await ask(`key ${MEDIA_KEYS[action]}`);
    },
  };
}
