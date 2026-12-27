using System.Collections.Concurrent;
using System.IO.Pipes;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using Modem.Core.Models;
namespace Modem.Core.Ipc;
internal sealed record PipeRequest(int id, string cmd, int? slot = null, string? number = null,
    int? call_id = null, string? digit = null, string? to = null, string? text = null,
    string? route = null, bool? mute = null, uint? receipt = null);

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
    private readonly ConcurrentDictionary<int, TaskCompletionSource<PipeCommandResult>> _pending = new();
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
                    await SmsReceiptAsync(null, ct).ConfigureAwait(false);
                    try { await SendAsync(new(NextId(), "refresh_calls"), 5000, ct).ConfigureAwait(false); } catch { }
                    try { await SendAsync(new(NextId(), "get_state"), 4000, ct).ConfigureAwait(false); } catch { }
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
        try
        {
            using var doc = JsonDocument.Parse(line);
            var root = doc.RootElement;
            if (!root.TryGetProperty("type", out var type)) return;
            if (type.ValueEquals("resp"))
            {
                if (!root.TryGetProperty("id", out var idEl) || !idEl.TryGetInt32(out int id)) return;
                var result = ParseResult(root);
                if (!_pending.TryRemove(id, out var tcs)) return;
                try
                {
                    if (result.Ok && root.TryGetProperty("calls", out _)) UpdateState(root);
                }
                finally { tcs.TrySetResult(result); }
                return;
            }
            if (type.ValueEquals("event") && root.TryGetProperty("event", out var evEl))
            {
                var evName = evEl.GetString();
                if (evName == "state_changed") UpdateState(root);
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
                    var sms = root.Deserialize(PipeJson.Default.IncomingSmsEvent);
                    if (sms != null && SmsReceived is { } receive)
                    {
                        receive(sms);
                        if (root.TryGetProperty("receipt", out var receipt))
                            _ = SmsReceiptAsync(receipt.GetUInt32(), _cts!.Token);
                    }
                }
            }
        }
        catch (JsonException) { }
    }
    private void UpdateState(JsonElement root)
    {
        if (root.Deserialize(PipeJson.Default.ModemStateSnapshot) is not { } state) return;
        LatestState = state;
        StateChanged?.Invoke(state);
    }
    private async Task SmsReceiptAsync(uint? receipt, CancellationToken ct)
    {
        try
        {
            int id = NextId();
            await SendAsync(new(id, receipt.HasValue ? "sms_ack" : "sms_sync",
                receipt: receipt), 15000, ct).ConfigureAwait(false);
        }
        catch (Exception) when (ct.IsCancellationRequested || !IsConnected) { }
        catch (IOException) { }
        catch (TimeoutException) { }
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
    private async Task<PipeCommandResult> SendAsync(PipeRequest payload, int timeoutMs, CancellationToken ct = default)
    {
        int id = payload.id;
        var writer = _writer;
        if (!IsConnected || writer is null)
            throw new IOException("Modem service not connected");
        var tcs = new TaskCompletionSource<PipeCommandResult>(TaskCreationOptions.RunContinuationsAsynchronously);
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
    public Task<PipeCommandResult> DialAsync(int slot, string number) =>
        SendAsync(new(NextId(), "dial", slot, number), 8000);
    public Task<PipeCommandResult> AnswerAsync(int slot, int callId) =>
        SendAsync(new(NextId(), "answer", slot, call_id: callId), 6000);
    public Task<PipeCommandResult> HangupAsync(int slot, int callId) =>
        SendAsync(new(NextId(), "hangup", slot, call_id: callId), 6000);
    public Task<PipeCommandResult> SendDtmfAsync(int slot, int callId, string digit) =>
        SendAsync(new(NextId(), "dtmf", slot, call_id: callId, digit: digit), 5000);
    public Task<PipeCommandResult> SendSmsAsync(int slot, string to, string text, int parts) =>
        SendAsync(new(NextId(), "send_sms", slot, to: to, text: text), 5000 + 15000 * parts);
    public Task<PipeCommandResult> SwitchSlotAsync(int slot) =>
        SendAsync(new(NextId(), "switch_slot", slot), 30000);
    public Task<PipeCommandResult> SetAudioAsync(string? route, bool? mute) =>
        SendAsync(new(NextId(), "set_audio", route: route, mute: mute), 4000);
    private static PipeCommandResult ParseResult(JsonElement root) => new()
    {
        Ok = root.TryGetProperty("ok", out var okEl) && okEl.GetBoolean(),
        Error = root.TryGetProperty("error", out var errEl) ? errEl.GetString() : null,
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
