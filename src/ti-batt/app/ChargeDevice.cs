using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Battery.App;

internal sealed class ChargeDevice : IDisposable
{
    private const uint ControlIoctl = 0x226044;
    private const uint ReadIoctl = 0x226048;
    private const uint ListenIoctl = 0x22604c;
    private readonly SafeFileHandle handle = CreateFileW(@"\\.\AlsChargeApp", 0x80000000, 3, 0, 3, 0, 0);
    private readonly AutoResetEvent changed = new(false);
    private RegisteredWaitHandle? listener;

    public bool Listen(Action update)
    {
        if (handle.IsInvalid || !DeviceIoControl(handle, ListenIoctl, changed.SafeWaitHandle.DangerousGetHandle(), (uint)IntPtr.Size,
                0, 0, out _, 0)) return false;
        listener = ThreadPool.RegisterWaitForSingleObject(changed, (_, _) => update(), null, Timeout.Infinite, false);
        return true;
    }

    public bool Read(out Snapshot state) =>
        DeviceIoControl(handle, ReadIoctl, 0, 0, out state, Snapshot.Size, out uint bytes, 0) &&
        bytes == Snapshot.Size && state.Control.Abi == 2;

    public bool Request(uint connection, uint mode, out Protocol state) =>
        DeviceIoControl(handle, ControlIoctl, new Command { Connection = connection, Mode = mode }, 8,
            out state, Protocol.Size, out uint bytes, 0) && bytes == Protocol.Size && state.Abi == 2;

    public void Dispose()
    {
        listener?.Unregister(null);
        handle.Dispose();
        changed.Dispose();
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Command { public uint Connection, Mode; }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Protocol
    {
        public static readonly uint Size = (uint)Marshal.SizeOf<Protocol>();
        public uint Abi, Connection, Supported, Tested, Active, Target, Busy;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Snapshot
    {
        public static readonly uint Size = (uint)Marshal.SizeOf<Snapshot>();
        public Protocol Control;
        public uint Valid, Soc, Temperature, PackMv;
        public int PackMa;
        public uint Remaining, Cell1, Cell2, UsbMv, Hold, FullMah;
        public ulong SampleTimeMs, UsbSampleTimeMs;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern SafeFileHandle CreateFileW(string path, uint access, uint share, nint security, uint disposition, uint flags, nint template);

    [DllImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(SafeFileHandle handle, uint code, in Command input, uint inputSize,
        out Protocol output, uint outputSize, out uint size, nint overlapped);

    [DllImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(SafeFileHandle handle, uint code, nint input, uint inputSize,
        out Snapshot output, uint outputSize, out uint size, nint overlapped);

    [DllImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(SafeFileHandle handle, uint code, in nint input, uint inputSize,
        nint output, uint outputSize, out uint size, nint overlapped);
}
