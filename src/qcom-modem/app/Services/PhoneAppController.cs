using System.Collections.Concurrent;
using Modem.Core.Ipc;
using Modem.Core.Models;
using Modem.Core.Sms;
using Modem.Core.Storage;
namespace Modem.App.Services;
public sealed class PhoneAppController : IAsyncDisposable
{
    private sealed class TrackedCall
    {
        public string Number { get; set; } = "";
        public string Direction { get; set; } = "outgoing";
        public string Mode { get; set; } = "Voice";
        public DateTimeOffset StartedAt { get; set; } = DateTimeOffset.Now;
        public DateTimeOffset? ConnectedAt { get; set; }
        public bool NotifiedIncoming { get; set; }
        public DateTimeOffset NextRejectAt { get; set; }
        public bool IsBlocked { get; set; }
    }
    private readonly ConcurrentDictionary<(int Slot, int Id), TrackedCall> _trackedCalls = new();
    public PipeModemClient Modem { get; }
    public PhoneDatabase Db { get; }
    private NotificationService Notifications { get; }
    public ModemStateSnapshot? CurrentState => Modem.LatestState;
    public IReadOnlyList<CallSession> ActiveCalls { get; private set; } = Array.Empty<CallSession>();
    public event Action? StateUpdated;
    public event Action? CallsUpdated;
    public event Action<string>? MessagesUpdated;
    public event Action? CallLogsUpdated;
    public event Action<string, int>? NavigateToConversation;
    public event Action? BringToForegroundRequested;
    public PhoneAppController()
    {
        var dbPath = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "Telephony", "data.db");
        Db = new PhoneDatabase(dbPath);
        Modem = new PipeModemClient("Telephony");
        Notifications = new NotificationService();
        Modem.ConnectionChanged += connected =>
        {
            if (!connected) ActiveCalls = Array.Empty<CallSession>();
            StateUpdated?.Invoke();
            CallsUpdated?.Invoke();
        };
        Modem.StateChanged += state =>
        {
            foreach (int slot in new[] { 0, 1 })
                OnCallStatusChanged(slot, state.Calls.Where(c => c.Slot == slot).ToList());
            StateUpdated?.Invoke();
            CallsUpdated?.Invoke();
        };
        Modem.CallStatusChanged += OnCallStatusChanged;
        Modem.SmsReceived += OnSmsFragmentReceived;
        Notifications.OpenConversationRequested += (peer, slot) =>
        {
            BringToForegroundRequested?.Invoke();
            NavigateToConversation?.Invoke(peer, slot);
        };
        Notifications.QuickReplySmsRequested += async (peer, slot, text) =>
        {
            await SendSmsAsync(slot, peer, text);
        };
        Notifications.AnswerCallRequested += async (slot, cid) =>
        {
            BringToForegroundRequested?.Invoke();
            await AnswerAsync(slot, cid);
        };
        Notifications.DeclineCallRequested += async (slot, cid) =>
        {
            await HangupAsync(slot, cid);
        };
    }
    public void Start()
    {
        Notifications.Initialize();
        _pendingLoop = PublishPendingAsync(_pendingStop.Token);
        Modem.Start();
    }
    public SimSlotInfo? GetSim(int slot) =>
        CurrentState?.Sims.FirstOrDefault(s => s.Slot == slot);
    public int GetDefaultSlot(ContactEntry? contact = null) => contact is { PreferredSlot: >= 0 } ? contact.PreferredSlot : CurrentState?.ActiveSlot ?? 0;
    public DateTimeOffset? GetCallStartedTime(int slot, int callId) =>
        _trackedCalls.TryGetValue((slot, callId), out var tc) ? tc.StartedAt : null;
    public DateTimeOffset? GetCallConnectedTime(int slot, int callId) =>
        _trackedCalls.TryGetValue((slot, callId), out var tc) ? tc.ConnectedAt : null;
    private static async Task<PipeCommandResult> CommandAsync(Func<Task<PipeCommandResult>> action)
    {
        try { return await action(); }
        catch (Exception ex) when (ex is IOException or TimeoutException or OperationCanceledException)
        {
            return new PipeCommandResult { Ok = false, Error = "基带连接中断或请求超时，请稍后重试" };
        }
    }
    public async Task<PipeCommandResult> DialAsync(int slot, string number)
    {
        if (string.IsNullOrWhiteSpace(number))
            return new PipeCommandResult { Ok = false, Error = "empty_number" };
        return await CommandAsync(() => Modem.DialAsync(slot, number.Trim()));
    }
    public Task<PipeCommandResult> AnswerAsync(int slot, int callId = 0) =>
        CommandAsync(() => Modem.AnswerAsync(slot, callId));
    public Task<PipeCommandResult> HangupAsync(int slot, int callId = 0) =>
        CommandAsync(() => Modem.HangupAsync(slot, callId));
    public Task<PipeCommandResult> SendDtmfAsync(int slot, int callId, string digit) =>
        CommandAsync(() => Modem.SendDtmfAsync(slot, callId, digit));
    public Task<PipeCommandResult> SetAudioAsync(string? route = null, bool? mute = null) =>
        CommandAsync(() => Modem.SetAudioAsync(route, mute));
    public Task<PipeCommandResult> SwitchSlotAsync(int slot) =>
        CommandAsync(() => Modem.SwitchSlotAsync(slot));
    public async Task<PipeCommandResult> SendSmsAsync(int slot, string peerNumber, string text)
    {
        if (string.IsNullOrWhiteSpace(peerNumber) || string.IsNullOrWhiteSpace(text))
            return new PipeCommandResult { Ok = false, Error = "请输入收件人和短信内容" };
        if (peerNumber.Trim().Length > 31)
            return new PipeCommandResult { Ok = false, Error = "收件人号码过长" };
        int parts = SmsSegmentHelper.Measure(text).SegmentCount;
        if (parts > SmsSegmentHelper.MaxSegments)
            return new PipeCommandResult { Ok = false, Error = $"短信超过 {SmsSegmentHelper.MaxSegments} 段，请分开发送" };
        var sim = GetSim(slot);
        var rec = new SmsMessageRecord
        {
            PeerNumber = peerNumber.Trim(),
            SlotId = slot,
            Iccid = sim?.Iccid ?? "",
            Carrier = sim?.Carrier ?? $"SIM {slot + 1}",
            IsOutgoing = true,
            Body = text,
            CreatedAt = DateTimeOffset.Now,
            IsRead = true,
            DeliveryStatus = "sending",
        };
        Db.AddSms(rec);
        MessagesUpdated?.Invoke(rec.PeerNumber);
        try
        {
            var res = await Modem.SendSmsAsync(slot, rec.PeerNumber, text, parts);
            Db.UpdateSmsStatus(rec.Id, res.Ok ? "sent" : "failed");
            MessagesUpdated?.Invoke(rec.PeerNumber);
            return res;
        }
        catch (Exception ex)
        {
            Db.UpdateSmsStatus(rec.Id, "failed");
            MessagesUpdated?.Invoke(rec.PeerNumber);
            return new PipeCommandResult { Ok = false, Error = ex.Message };
        }
    }
    private void OnCallStatusChanged(int slot, IReadOnlyList<CallSession> calls)
    {
        var missing = _trackedCalls.Keys.Where(k => k.Slot == slot && !calls.Any(c => c.CallId == k.Id))
            .Select(k => new CallSession { Slot = slot, CallId = k.Id, State = "ended" }).ToList();
        calls = calls.Concat(missing).ToList();
        var visibleCalls = ActiveCalls.Where(c => c.Slot != slot).ToList();
        var sim = GetSim(slot);
        foreach (var c in calls)
        {
            if (!_trackedCalls.TryGetValue((slot, c.CallId), out var tc))
            {
                if (c.IsEnded) continue;
                tc = new TrackedCall
                {
                    Number = c.Number,
                    Direction = c.Direction == "incoming" ? "incoming" : "outgoing",
                    Mode = c.Mode,
                    StartedAt = DateTimeOffset.Now,
                };
                _trackedCalls[(slot, c.CallId)] = tc;
            }
            if (!string.IsNullOrWhiteSpace(c.Number)) tc.Number = c.Number;
            if (!string.IsNullOrWhiteSpace(c.Mode)) tc.Mode = c.Mode;
            if (c.IsIncoming && c.Direction != "outgoing" && Db.IsPeerBlocked(tc.Number))
            {
                tc.IsBlocked = true;
                tc.Direction = "incoming";
            }
            if (tc.IsBlocked && !c.IsEnded)
            {
                if (c.CallId > 0 && DateTimeOffset.Now >= tc.NextRejectAt)
                {
                    tc.NextRejectAt = DateTimeOffset.Now.AddSeconds(7);
                    _ = CommandAsync(() => Modem.HangupAsync(slot, c.CallId));
                }
                continue;
            }
            if (!c.IsEnded) visibleCalls.Add(c);
            if (c.IsActive && tc.ConnectedAt is null)
            {
                tc.ConnectedAt = DateTimeOffset.Now;
                Notifications.ClearIncomingCallToast(slot, c.CallId);
            }
            if (c.IsIncoming)
            {
                if (!tc.NotifiedIncoming)
                {
                    tc.NotifiedIncoming = true;
                    string num = string.IsNullOrWhiteSpace(tc.Number) ? "未知号码" : tc.Number;
                    string name = Db.ResolveDisplayName(num);
                    Notifications.ShowIncomingCallToast(slot, c.CallId, sim?.Carrier ?? "", num, name);
                    BringToForegroundRequested?.Invoke();
                }
            }
            if (c.IsEnded)
            {
                if (tc.NotifiedIncoming) Notifications.ClearIncomingCallToast(slot, c.CallId);
                _trackedCalls.TryRemove((slot, c.CallId), out _);
                int dur = tc.ConnectedAt.HasValue
                    ? Math.Max(1, (int)(DateTimeOffset.Now - tc.ConnectedAt.Value).TotalSeconds)
                    : 0;
                string dir = (tc.Direction == "incoming" && dur == 0) ? "missed" : tc.Direction;
                Db.AddCallLog(new CallLogEntry
                {
                    Number = string.IsNullOrWhiteSpace(tc.Number) ? "未知号码" : tc.Number,
                    SlotId = slot,
                    Iccid = sim?.Iccid ?? "",
                    Carrier = sim?.Carrier ?? $"SIM {slot + 1}",
                    Direction = dir,
                    Mode = tc.Mode,
                    StartedAt = tc.StartedAt,
                    DurationSeconds = dur,
                    IsBlocked = tc.IsBlocked,
                });
                CallLogsUpdated?.Invoke();
            }
        }
        ActiveCalls = visibleCalls.OrderBy(c => c.IsIncoming ? 0 : c.IsActive ? 1 : 2)
            .ThenBy(c => GetCallStartedTime(c.Slot, c.CallId)).ThenBy(c => c.Slot).ThenBy(c => c.CallId).ToArray();
        CallsUpdated?.Invoke();
    }
    private readonly CancellationTokenSource _pendingStop = new();
    private Task _pendingLoop = Task.CompletedTask;
    private async Task PublishPendingAsync(CancellationToken token)
    {
        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(2));
        try
        {
            do
            {
                foreach (var peer in Db.PublishIncompleteSms().Distinct()) MessagesUpdated?.Invoke(peer);
            } while (await timer.WaitForNextTickAsync(token).ConfigureAwait(false));
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
    }
    private void OnSmsFragmentReceived(IncomingSmsEvent ev)
    {
        var sim = GetSim(ev.Slot);
        if (string.IsNullOrWhiteSpace(ev.Iccid)) ev.Iccid = sim?.Iccid ?? "";
        var result = Db.StoreIncomingSms(ev, sim?.Carrier ?? $"SIM {ev.Slot + 1}");
        if (result is null || result.Message.DeliveryStatus == "receiving") return;
        var rec = result.Message;
        MessagesUpdated?.Invoke(rec.PeerNumber);
        if (result.ShouldNotify)
        {
            string display = Db.ResolveDisplayName(rec.PeerNumber);
            _ = Task.Run(() =>
            {
                if (!Db.IsPeerBlocked(rec.PeerNumber))
                    Notifications.ShowSmsToast(rec.PeerNumber, display, rec.SlotId, rec.Carrier, rec.Body);
            });
        }
    }
    public async ValueTask DisposeAsync()
    {
        _pendingStop.Cancel();
        await _pendingLoop;
        _pendingStop.Dispose();
        Notifications.Dispose();
        await Modem.DisposeAsync();
        Db.Dispose();
    }
}
