using System.Runtime.InteropServices;
using System.Threading.Channels;
using Microsoft.Win32.SafeHandles;

namespace USB.App;

internal sealed class UsbLink : UsbPort
{
    private readonly Channel<byte[]> queue = Channel.CreateBounded<byte[]>(64);
    private long last;
    public bool Ready => Interlocked.Read(ref last) is long tick && tick != 0 && Environment.TickCount64 - tick < 1500;

    public UsbLink(bool game) => worker = Task.Run(() => Connect((file, pipe, _) => Run(file, pipe, game)));

    public void Send(byte[] data)
    {
        if (Ready && !queue.Writer.TryWrite(data)) Dispose();
    }

    private unsafe void Run(SafeFileHandle file, uint pipe, bool game)
    {
        using var done = new ManualResetEvent(false);
        WaitHandle[] waits = [done, stop.Token.WaitHandle];
        int length = game ? 15 : 8;
        byte* frame = stackalloc byte[length];
        var payload = new Span<byte>(frame + 2, length - 2);
        payload.Clear();
        frame[0] = 0x55;
        frame[1] = 1;
        if (game) payload[0] = 4;
        while (!stop.IsCancellationRequested)
        {
            if (!game) payload.Clear();
            if (queue.Reader.TryRead(out var data)) data.CopyTo(payload);
            if (Io(file, waits, 0x22c00d, &pipe, frame, length) != length) break;
            Interlocked.Exchange(ref last, Environment.TickCount64);
            if (!queue.Reader.TryPeek(out _))
            {
                using var wake = CancellationTokenSource.CreateLinkedTokenSource(stop.Token);
                wake.CancelAfter(400);
                try { queue.Reader.WaitToReadAsync(wake.Token).AsTask().GetAwaiter().GetResult(); }
                catch (OperationCanceledException) { }
            }
        }
    }

}

internal abstract class UsbPort : IDisposable
{
    protected readonly CancellationTokenSource stop = new();
    protected Task worker = Task.CompletedTask;
    public bool Finished => worker.IsCompleted;
    public void Dispose() => stop.Cancel();

    protected unsafe void Connect(Action<SafeFileHandle, uint, uint> run)
    {
        Guid id = new("FC8DADC9-F12A-427B-A314-089105AD5684");
        char* name = stackalloc char[512];
        if (CM_Get_Device_Interface_ListW(&id, null, name, 512, 0) != 0 || *name == 0) return;
        using var file = CreateFileW(name, 0xc0000000, 3, 0, 3, 0x40000000, 0);
        if (file.IsInvalid) return;
        using var done = new ManualResetEvent(false);
        WaitHandle[] waits = [done, stop.Token.WaitHandle];
        byte* info = stackalloc byte[748];
        new Span<byte>(info, 748).Clear();
        if (Io(file, waits, 0x22c022, null, info, 748) < 0) return;
        byte* iface = info + 196;
        uint pipe = 0, output = 0;
        for (int i = 0; i < Math.Min(16, (int)iface[1]); i++)
        {
            byte* ep = iface + 4 + i * 12;
            if (ep[2] == 1 && ep[3] == 2) output = *(uint*)(ep + 8);
            if (ep[2] == 0x81 && ep[3] == 2) pipe = *(uint*)(ep + 8);
        }
        if (pipe == 0 || output == 0 || Io(file, waits, 0x22c02c, null, null, 0) < 0) return;
        run(file, pipe, output);
    }

    protected static unsafe int Io(SafeFileHandle file, WaitHandle[] waits, uint code, uint* pipe, byte* data, int length)
    {
        NativeOverlapped op = new() { EventHandle = waits[0].SafeWaitHandle.DangerousGetHandle() };
        if (!DeviceIoControl(file, code, pipe, pipe == null ? 0u : 4u, data, length, null, &op))
        {
            if (Marshal.GetLastPInvokeError() != 997) return -1;
            if (WaitHandle.WaitAny(waits) != 0) CancelIoEx(file, &op);
        }
        return GetOverlappedResult(file, &op, out uint bytes, true) ? (int)bytes : -1;
    }

    [DllImport("cfgmgr32.dll", ExactSpelling = true)]
    private static extern unsafe int CM_Get_Device_Interface_ListW(Guid* id, char* device, char* names, uint size, uint flags);
    [DllImport("kernel32.dll", ExactSpelling = true)]
    private static extern unsafe SafeFileHandle CreateFileW(char* name, uint access, uint share, nint security, uint mode, uint flags, nint template);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern unsafe bool DeviceIoControl(SafeFileHandle file, uint code, uint* input, uint size, byte* data, int length, uint* bytes, NativeOverlapped* op);
    [DllImport("kernel32.dll")]
    private static extern unsafe bool GetOverlappedResult(SafeFileHandle file, NativeOverlapped* op, out uint bytes, bool wait);
    [DllImport("kernel32.dll")]
    private static extern unsafe bool CancelIoEx(SafeFileHandle file, NativeOverlapped* op);
}
