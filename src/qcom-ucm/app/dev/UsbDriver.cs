using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace USB.App;

internal sealed unsafe class UsbDriver : IDisposable
{
    private SafeFileHandle? file;
    private int input;
    internal const int Screen = 0, Camera = 1 << 8, Audio = 2 << 8, Controls = 3 << 8, Network = 5 << 8, Serial = 6 << 8;
    internal const int PacketSize = 65540;
    private const int Size = 2056;

    public void Dispose() => file?.Dispose();

    private int Call(void* data, int length, int output = 0)
    {
        if (file == null || file.IsInvalid)
        {
            file = CreateFileW(@"\\.\UsbFunctionControl", 0xc0000000, 0, 0, 3, 0, 0);
            if (file.IsInvalid) throw new Win32Exception();
        }
        if (DeviceIoControl(file, 0x22e004, data, length, data, output, out int bytes, 0)) return bytes;
        if (*(int*)data != 11) throw new Win32Exception();
        input = 0;
        return 0;
    }

    public void Select(int mode) => Call(&mode, 4);

    public void Input(int mode)
    {
        if (input == mode) return;
        Select(Controls | mode);
        input = mode;
    }

    internal int ReadStream(int channel, byte* data, int size = PacketSize)
    {
        *(int*)data = channel | 13;
        return Call(data, 4, size) - 4;
    }

    internal bool WriteStream(int channel, byte* data, int length, int session)
    {
        *(int*)data = channel | 14;
        *(int*)(data + 4) = session;
        return Call(data, length + 8, 4) != 0;
    }

    internal bool SendStream(int channel, byte* data, int length, int session, long deadline, CancellationToken stop)
    {
        while (!WriteStream(channel, data, length, session))
        {
            if (stop.IsCancellationRequested || Environment.TickCount64 >= deadline) return false;
            Thread.Sleep(1);
        }
        return true;
    }

    public bool ReadFrame(byte[] packet, MemoryStream frame, CancellationToken stop)
    {
        frame.SetLength(0);
        long end = Environment.TickCount64 + 3000;
        fixed (byte* data = packet)
        {
            while (!stop.IsCancellationRequested && Environment.TickCount64 < end)
            {
                int count = ReadStream(Screen, data);
                if (count == 0) { Thread.Sleep(*(int*)data == 0 ? 30 : 1); continue; }
                if (frame.Length + count > 4194304) throw new InvalidDataException();
                frame.Write(packet, 4, count);
                if (count % 512 == 0) continue;
                if (frame.GetBuffer().AsSpan(0, (int)frame.Length) is [0xff, 0xd8, ..]) return true;
                frame.SetLength(0);
            }
        }
        return false;
    }

    public void Terminal(CancellationToken stop)
    {
        byte[] read = new byte[516], write = new byte[16392];
        int last = 0;
        while (!stop.IsCancellationRequested)
        {
            int count, session;
            fixed (byte* rx = read)
            {
                count = ReadStream(Serial, rx, read.Length);
                session = *(int*)rx;
            }
            if (session == 0 || session == last) { Thread.Sleep(30); continue; }
            last = session;
            TerminalSession.Run(this, session, read, write, count, stop);
        }
    }

    public void Send(ReadOnlySpan<byte> report)
    {
        byte* data = stackalloc byte[17];
        *(int*)data = 11;
        report.CopyTo(new Span<byte>(data + 4, 13));
        Call(data, 4 + report.Length);
    }

    public void Mount(int mode, int gib, string path)
    {
        if (path.Length > 1023) throw new PathTooLongException();
        int* data = stackalloc int[Size / 4];
        data[0] = 7 + mode;
        data[1] = gib;
        var name = new Span<char>(data + 2, 1024);
        name.Clear();
        path.CopyTo(name);
        Call(data, Size);
    }

    public (int Mode, int Flags, string Path) State()
    {
        int* data = stackalloc int[Size / 4];
        data[0] = 0;
        Call(data, 4, Size);
        return (data[0] - 7, data[1], new string((char*)(data + 2)));
    }

    [DllImport("kernel32.dll", SetLastError = true, ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern SafeFileHandle CreateFileW(string path, uint access, uint share, nint security, int mode, int flags, nint template);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool DeviceIoControl(SafeFileHandle file, uint code, void* input, int size, void* data, int length, out int bytes, nint op);
}
