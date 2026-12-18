using System.Collections.Concurrent;
using System.IO.Pipes;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using Modem.Core.Models;
namespace Modem.Core.Ipc;
internal sealed record PipeRequest(int id, string cmd, int? slot = null, string? number = null,
    int? call_id = null, string? digit = null, string? to = null, string? text = null,
    string? route = null, bool? mute = null);

[JsonSourceGenerationOptions(DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull)]
[JsonSerializable(typeof(PipeRequest))]
[JsonSerializable(typeof(ModemStateSnapshot))]
[JsonSerializable(typeof(List<CallSession>))]
[JsonSerializable(typeof(IncomingSmsEvent))]
internal partial class PipeJson : JsonSerializerContext { }

public sealed class PipeModemClient : IAsyncDisposable
{
    private readonly string _pipeName;
    private readonly SemaphoreSlim _writeLock = new(1, 1);
    private readonly ConcurrentDictionary<int, TaskCompletionSource<JsonDocument>> _pending = new();
    private CancellationTokenSource? _cts;
    private Task? _loopTask;
    private NamedPipeClientStream? _pipe;
    private StreamWriter? _writer;
    private int _nextId;
    private int _disposed;
    public bool IsConnected { get; private set; }
    public ModemStateSnapshot? LatestState { get; private set; }
    public event Action<bool>? ConnectionChanged;
    public event Action<ModemStateSnapshot>? StateChanged;
    public event Action<int, IReadOnlyList<CallSession>>? CallStatusChanged;
    public event Action<IncomingSmsEvent>? SmsReceived;
    public PipeModemClient(string pipeName = "Telephony")
    {
        _pipeName = pipeName;
    }
    public void Start()
    {
        ObjectDisposedException.ThrowIf(Volatile.Read(ref _disposed) != 0, this);
        if (_cts != null) return;
        _cts = new CancellationTokenSource();
        _loopTask = Task.Run(() => ConnectionLoopAsync(_cts.Token));
    }
    private async Task ConnectionLoopAsync(CancellationToken ct)
    {
        while (!ct.IsCancellationRequested)
        {
            NamedPipeClientStream? pipe = null;
            try
            {
                pipe = new NamedPipeClientStream(".", _pipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
                await pipe.ConnectAsync(3000, ct).ConfigureAwait(false);
                _pipe = pipe;
                _writer = new StreamWriter(pipe, new UTF8Encoding(false), 4096, leaveOpen: true) { AutoFlush = true, NewLine = "\n" };
                IsConnected = true;
                ConnectionChanged?.Invoke(true);
                _ = Task.Run(async () =>
                {
                    try { await RefreshCallsAsync(ct).ConfigureAwait(false); } catch { }
                    try { await GetStateAsync(ct).ConfigureAwait(false); } catch { }
                }, ct);
                using var reader = new StreamReader(pipe, Encoding.UTF8, false, 4096, leaveOpen: true);
                while (!ct.IsCancellationRequested && pipe.IsConnected)
                {
                    var line = await reader.ReadLineAsync(ct).ConfigureAwait(false);
                    if (line is null) break;
                    if (line.Length == 0) continue;
                    HandleIncomingLine(line);
                }
            }
            catch (OperationCanceledException)
            {
                break;
            }
            catch
            {
            }
            finally
            {
                if (IsConnected)
                {
                    IsConnected = false;
                    ConnectionChanged?.Invoke(false);
                }
                FailAllPending("disconnected");
                _writer = null;
                _pipe = null;
                if (pipe != null)
                {
                    try { await pipe.DisposeAsync().ConfigureAwait(false); } catch { }
                }
            }
            try { await Task.Delay(1500, ct).ConfigureAwait(false); } catch { break; }
        }
    }
    private void HandleIncomingLine(string line)
    {
        JsonDocument? doc = null;
        try
        {
            doc = JsonDocument.Parse(line);
            var root = doc.RootElement;
            if (!root.TryGetProperty("type", out var typeEl))
            {
                doc.Dispose();
                return;
            }
            var msgType = typeEl.GetString();
            if (msgType == "resp")
            {
                if (root.TryGetProperty("id", out var idEl) && idEl.TryGetInt32(out var id) &&
                    _pending.TryRemove(id, out var tcs))
                {
                    if (root.TryGetProperty("calls", out _) && root.TryGetProperty("ok", out var ok) && ok.GetBoolean())
                    {
                        try
                        {
                            var state = JsonSerializer.Deserialize(line, PipeJson.Default.ModemStateSnapshot);
                            if (state != null)
                            {
                                LatestState = state;
                                StateChanged?.Invoke(state);
                            }
                        }
                        catch { }
                    }
                    if (!tcs.TrySetResult(doc)) doc.Dispose();
                    return;
                }
                doc.Dispose();
                return;
            }
            if (msgType == "event" && root.TryGetProperty("event", out var evEl))
            {
                var evName = evEl.GetString();
                if (evName == "state_changed")
                {
                    var snap = JsonSerializer.Deserialize(line, PipeJson.Default.ModemStateSnapshot);
                    if (snap != null)
                    {
                        LatestState = snap;
                        StateChanged?.Invoke(snap);
                    }
                }
                else if (evName == "call_status")
                {
                    int slot = root.TryGetProperty("slot", out var sEl) ? sEl.GetInt32() : 0;
                    var calls = root.TryGetProperty("calls", out var cEl)
                        ? JsonSerializer.Deserialize(cEl, PipeJson.Default.ListCallSession) ?? new List<CallSession>()
                        : new List<CallSession>();
                    if (LatestState != null)
                        LatestState.Calls = LatestState.Calls.Where(c => c.Slot != slot).Concat(calls).ToList();
                    CallStatusChanged?.Invoke(slot, calls);
                }
                else if (evName == "sms_received")
                {
                    var sms = JsonSerializer.Deserialize(line, PipeJson.Default.IncomingSmsEvent);
                    if (sms != null) SmsReceived?.Invoke(sms);
                }
            }
            doc.Dispose();
        }
        catch
        {
            doc?.Dispose();
        }
    }
    private void FailAllPending(string reason)
    {
        foreach (var kv in _pending)
        {
            if (_pending.TryRemove(kv.Key, out var tcs))
            {
                tcs.TrySetException(new IOException(reason));
            }
        }
    }
    private async Task<JsonDocument> SendRawAsync(PipeRequest payload, int id, int timeoutMs, CancellationToken ct)
    {
        var writer = _writer;
        if (!IsConnected || writer is null)
            throw new IOException("Modem service not connected");
        var tcs = new TaskCompletionSource<JsonDocument>(TaskCreationOptions.RunContinuationsAsynchronously);
        _pending[id] = tcs;
        try
        {
            var json = JsonSerializer.Serialize(payload, PipeJson.Default.PipeRequest);
            await _writeLock.WaitAsync(ct).ConfigureAwait(false);
            try
            {
                await writer.WriteLineAsync(json.AsMemory(), ct).ConfigureAwait(false);
            }
            finally
            {
                _writeLock.Release();
            }
            using var timeoutCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            timeoutCts.CancelAfter(timeoutMs);
            using var reg = timeoutCts.Token.Register(() =>
            {
                if (_pending.TryRemove(id, out var removed))
                {
                    if (ct.IsCancellationRequested) removed.TrySetCanceled(ct);
                    else removed.TrySetException(new TimeoutException("IPC request timed out"));
                }
            });
            return await tcs.Task.ConfigureAwait(false);
        }
        catch
        {
            _pending.TryRemove(id, out _);
            throw;
        }
    }
    private int NextId() => Interlocked.Increment(ref _nextId);
    public async Task<ModemStateSnapshot?> GetStateAsync(CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "get_state"), id, 4000, ct).ConfigureAwait(false);
        var result = ParseResult(doc.RootElement);
        if (!result.Ok) throw new IOException(result.Error ?? "State request failed");
        return JsonSerializer.Deserialize(doc.RootElement, PipeJson.Default.ModemStateSnapshot);
    }
    public async Task<PipeCommandResult> DialAsync(int slot, string number, CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "dial", slot, number), id, 8000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> RefreshCallsAsync(CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "refresh_calls"), id, 5000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> AnswerAsync(int slot, int callId = 0, CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "answer", slot, call_id: callId), id, 6000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> HangupAsync(int slot, int callId = 0, CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "hangup", slot, call_id: callId), id, 6000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> SendDtmfAsync(int slot, int callId, string digit, CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "dtmf", slot, call_id: callId, digit: digit), id, 5000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> SendSmsAsync(int slot, string to, string text, CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "send_sms", slot, to: to, text: text), id, 25000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> SwitchSlotAsync(int slot, CancellationToken ct = default)
    {
        int id = NextId();
        using var doc = await SendRawAsync(new PipeRequest(id, "switch_slot", slot), id, 8000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    public async Task<PipeCommandResult> SetAudioAsync(string? route = null, bool? mute = null, CancellationToken ct = default)
    {
        int id = NextId();
        var payload = new PipeRequest(id, "set_audio", route: route ?? "", mute: mute);
        using var doc = await SendRawAsync(payload, id, 4000, ct).ConfigureAwait(false);
        return ParseResult(doc.RootElement);
    }
    private static PipeCommandResult ParseResult(JsonElement root) => new()
    {
        Ok = root.TryGetProperty("ok", out var okEl) && okEl.GetBoolean(),
        Error = root.TryGetProperty("error", out var errEl) ? errEl.GetString() : null,
        CallId = root.TryGetProperty("call_id", out var cEl) && cEl.TryGetInt32(out var cid) ? cid : 0,
        MsgId = root.TryGetProperty("msg_id", out var mEl) && mEl.TryGetInt32(out var mid) ? mid : 0,
        Parts = root.TryGetProperty("parts", out var pEl) && pEl.TryGetInt32(out var p) ? p : 0,
    };
    public async ValueTask DisposeAsync()
    {
        if (Interlocked.Exchange(ref _disposed, 1) != 0) return;
        if (_cts != null)
        {
            _cts.Cancel();
            _pipe?.Dispose();
            if (_loopTask != null)
            {
                try { await _loopTask.ConfigureAwait(false); } catch { }
            }
            _cts.Dispose();
            _cts = null;
        }
        _writeLock.Dispose();
    }
}
