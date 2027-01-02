using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Firmware;

public enum FirmwareProblemKind
{
    /// <summary>The file in the app is damaged, or the deck does not accept it.</summary>
    Refused,
    /// <summary>The deck could not write it.</summary>
    NotWritten,
    /// <summary>The cable or the deck went away while the firmware was sent, or the deck stopped answering.</summary>
    Interrupted,
    /// <summary>The deck started its old firmware again.</summary>
    WentBack,
    /// <summary>Nothing was heard from the deck after its restart.</summary>
    Silent,
}

public enum FirmwareStage { Sending, Restarting, Done, Failed }

/// <param name="Part">Of the image, 0…1, while sending.</param>
public sealed record FirmwareProgress(
    FirmwareStage Stage, double Part = 0, string Version = "", FirmwareProblemKind Problem = default)
{
    public bool IsRunning => Stage is FirmwareStage.Sending or FirmwareStage.Restarting;

    /// <summary>The key of the text that says this; {percent} or {version} go with it.</summary>
    public string TextKey => Stage switch
    {
        FirmwareStage.Sending => "firmware.sending",
        FirmwareStage.Restarting => "firmware.restarting",
        FirmwareStage.Done => "firmware.done",
        _ => "firmware.failed." + Problem switch
        {
            FirmwareProblemKind.NotWritten => "not_written",
            FirmwareProblemKind.WentBack => "went_back",
            _ => Problem.ToString().ToLowerInvariant(),
        },
    };
}

/// <param name="NeedsUsb">Updates go over a cable only.</param>
public sealed record FirmwareOffer(string Version, bool NeedsUsb);

/// <summary>How long the updater waits: for one answer, for the deck's Hello after the restart, and for its trial.</summary>
public sealed record FirmwareTiming(TimeSpan Answer, TimeSpan Restart, TimeSpan Trial)
{
    // The deck keeps a new firmware after 20 s (firmware/src/update/fw_trial.h); until then it can still go back.
    public static FirmwareTiming Default { get; } =
        new(TimeSpan.FromSeconds(20), TimeSpan.FromSeconds(60), TimeSpan.FromSeconds(25));
}

/// <summary>
/// Sends a deck the firmware that came with the app (docs/FIRMWARE-UPDATE.md) and says how it went. Only when the user
/// asks for it, and only over USB. The deck checks the file and goes back by itself if the new firmware does not work.
/// The Mac app's <c>FirmwareUpdater</c>.
/// </summary>
public sealed class FirmwareUpdater : IDisposable
{
    private const int ChunkSize = 4096;

    private sealed class Run(FirmwareFile file)
    {
        public FirmwareFile File { get; } = file;
        public LinkToken? Link;
        public uint Seq;
        public bool Finishing, Restarted, Trying;
        public ITimer? Deadline;
    }

    private readonly object _gate = new();
    private readonly IDeckLinks _links;
    private readonly FirmwareLibrary _library;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly FirmwareTiming _timing;
    private readonly Dictionary<string, Run> _runs = new(StringComparer.Ordinal);
    private readonly Dictionary<string, FirmwareProgress> _states = new(StringComparer.Ordinal);

    public FirmwareUpdater(IDeckLinks links, FirmwareLibrary library, TimeProvider time, ILinkLog log,
        FirmwareTiming? timing = null)
    {
        _links = links;
        _library = library;
        _time = time;
        _log = log;
        _timing = timing ?? FirmwareTiming.Default;
        links.MessageReceived += OnMessage;
        links.Changed += OnLinksChanged;
    }

    public event Action? Changed;

    public void Dispose()
    {
        _links.MessageReceived -= OnMessage;
        _links.Changed -= OnLinksChanged;
        lock (_gate)
        {
            foreach (var run in _runs.Values) run.Deadline?.Dispose();
            _runs.Clear();
        }
    }

    /// <summary>The latest update of the deck since the app started.</summary>
    public FirmwareProgress? StateOf(string deviceId)
    {
        lock (_gate) return _states.GetValueOrDefault(deviceId);
    }

    /// <summary>The newer firmware the app has for this connected deck.</summary>
    public FirmwareOffer? OfferFor(string deviceId)
    {
        if (_links.Find(deviceId) is not { } deck || deck.Hello.Capabilities?.FirmwareUpdate != true) return null;
        if (_library.VersionFor(deck.Hello.BoardId) is not { } version) return null;
        if (FirmwareVersion.Parse(version) is not { } fresh || FirmwareVersion.Parse(deck.Hello.FirmwareVersion) is not { } old
            || fresh.CompareTo(old) <= 0) return null;
        return new FirmwareOffer(version, !deck.Links.Contains(LinkKind.Usb));
    }

    public void Update(string deviceId)
    {
        if (OfferFor(deviceId) is not { NeedsUsb: false } || _links.Find(deviceId) is not { } deck) return;
        var file = _library.FileFor(deck.Hello.BoardId);
        Run run;
        lock (_gate)
        {
            if (_runs.ContainsKey(deviceId)) return;
            if (file is null)
            {
                _log.Write(LogLevel.Error, "the firmware file is damaged");
                _states[deviceId] = new FirmwareProgress(FirmwareStage.Failed, Problem: FirmwareProblemKind.Refused);
                run = null!;
            }
            else
            {
                run = _runs[deviceId] = new Run(file);
                _states[deviceId] = new FirmwareProgress(FirmwareStage.Sending);
            }
        }
        Changed?.Invoke();
        if (file is null) return;
        _log.Write(LogLevel.Info, $"sending firmware {file.Version} to {deviceId}");
        Send(deviceId, run, new Envelope { FirmwareBegin = new FirmwareBegin { Header = ByteString.CopyFrom(file.Header) } });
    }

    private void Send(string deviceId, Run run, Envelope body)
    {
        Wait(deviceId, run, _timing.Answer, Failed(FirmwareProblemKind.Interrupted));
        _ = Task.Run(async () =>
        {
            // The first message goes on the best link, which is the cable; every later one on the same link.
            var sent = await _links.SendTrackedAsync(deviceId, body, run.Link).ConfigureAwait(false);
            if (sent.Result != SendResult.Sent || sent.Link != LinkKind.Usb)
            {
                End(deviceId, run, Failed(FirmwareProblemKind.Interrupted));
                return;
            }
            lock (_gate)
            {
                run.Link = sent.Token;
                run.Seq = sent.Seq;
            }
        });
    }

    private void OnMessage(DeckMessage message)
    {
        Run? run;
        lock (_gate)
        {
            if (!_runs.TryGetValue(message.DeviceId, out run) || run.Restarted || message.Link != LinkKind.Usb) return;
            if (run.Link is { } link && message.Token != link) return;
        }
        var id = message.DeviceId;
        switch (message.Envelope.BodyCase)
        {
            case Envelope.BodyOneofCase.FirmwareStatus:
                Answered(id, run, message.Envelope.FirmwareStatus);
                break;
            case Envelope.BodyOneofCase.Error:
                lock (_gate)
                    if (message.Envelope.Error.InReplyTo != run.Seq) return;
                End(id, run, Failed(FirmwareProblemKind.Refused));
                break;
        }
    }

    private void Answered(string deviceId, Run run, FirmwareStatus status)
    {
        if (status.State == FirmwareState.Restarting)
        {
            Restarting(deviceId, run);
            return;
        }
        if (status.State == FirmwareState.Receiving && !run.Finishing)
        {
            var image = run.File.Image;
            if (status.Written > image.Length)
            {
                End(deviceId, run, Failed(FirmwareProblemKind.Refused));
                return;
            }
            var offset = (int)status.Written;
            Set(deviceId, new FirmwareProgress(FirmwareStage.Sending, (double)offset / image.Length));
            if (offset == image.Length)
            {
                run.Finishing = true;
                Send(deviceId, run, new Envelope { FirmwareFinish = new FirmwareFinish() });
            }
            else
            {
                var data = ByteString.CopyFrom(image, offset, Math.Min(ChunkSize, image.Length - offset));
                Send(deviceId, run, new Envelope { FirmwareChunk = new FirmwareChunk { Offset = status.Written, Data = data } });
            }
            return;
        }
        _log.Write(LogLevel.Error, $"{deviceId} refused the firmware: {status.Problem}");
        End(deviceId, run, Failed(status.Problem is FirmwareProblem.Flash or FirmwareProblem.BadImage
            ? FirmwareProblemKind.NotWritten : FirmwareProblemKind.Refused));
    }

    private void OnLinksChanged()
    {
        KeyValuePair<string, Run>[] running;
        lock (_gate) running = _runs.ToArray();
        foreach (var (id, run) in running)
        {
            var deck = _links.Find(id);
            if (run.Restarted)
            {
                // Power lost during the trial means the old firmware, so nothing is certain before the next Hello.
                if (deck is null)
                {
                    run.Trying = false;
                    Wait(id, run, _timing.Restart, Failed(FirmwareProblemKind.Silent));
                }
                else if (!run.Trying)
                {
                    if (deck.Hello.FirmwareVersion != run.File.Version)
                    {
                        // Another link of the deck may still be there from before the restart: only the cable tells.
                        if (deck.Links.Contains(LinkKind.Usb)) End(id, run, Failed(FirmwareProblemKind.WentBack));
                        continue;
                    }
                    run.Trying = true;
                    Wait(id, run, _timing.Trial, new FirmwareProgress(FirmwareStage.Done, Version: run.File.Version));
                }
            }
            else if (deck is null || !deck.Links.Contains(LinkKind.Usb))
            {
                // The answer to the last message can get lost in the restart it announces.
                if (run.Finishing) Restarting(id, run);
                else End(id, run, Failed(FirmwareProblemKind.Interrupted));
            }
        }
    }

    private void Restarting(string deviceId, Run run)
    {
        run.Restarted = true;
        Set(deviceId, new FirmwareProgress(FirmwareStage.Restarting));
        Wait(deviceId, run, _timing.Restart, Failed(FirmwareProblemKind.Silent));
    }

    private static FirmwareProgress Failed(FirmwareProblemKind problem) => new(FirmwareStage.Failed, Problem: problem);

    private void Set(string deviceId, FirmwareProgress state)
    {
        lock (_gate)
        {
            var before = _states.GetValueOrDefault(deviceId);
            _states[deviceId] = state;
            // Hundreds of pieces go to a deck: the app redraws only when the shown number changes.
            if (before?.Stage == state.Stage && (int)(before.Part * 100) == (int)(state.Part * 100)) return;
        }
        Changed?.Invoke();
    }

    private void Wait(string deviceId, Run run, TimeSpan time, FirmwareProgress then)
    {
        lock (_gate)
        {
            run.Deadline?.Dispose();
            if (!_runs.TryGetValue(deviceId, out var current) || current != run) return;
            run.Deadline = _time.CreateTimer(_ => End(deviceId, run, then), null, time, Timeout.InfiniteTimeSpan);
        }
    }

    private void End(string deviceId, Run run, FirmwareProgress state)
    {
        lock (_gate)
        {
            if (!_runs.TryGetValue(deviceId, out var current) || current != run) return;
            _runs.Remove(deviceId);
            run.Deadline?.Dispose();
            _states[deviceId] = state;
        }
        _log.Write(LogLevel.Info, $"firmware of {deviceId}: {state.TextKey}");
        Changed?.Invoke();
    }
}
