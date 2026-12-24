using System.Runtime.InteropServices;

namespace USB.App;

public sealed partial class MainWindow
{
    private volatile bool mirrorLive;
    private volatile int mirrorRate;

    [DllImport("UsbDevice.dll")]
    private static extern unsafe int Capture(ref nint state, byte* frame, int limit, out int length, byte* command, int rate = 0);

    [DllImport("UsbDevice.dll")]
    private static extern unsafe int MirrorTransfer(nint state, byte* input, int size, byte* output);

    private unsafe void ShareMirror(CancellationToken stop)
    {
        nint state = 0;
        long deadline = 0, blocked = 0;
        int session = 0, offset = 0, length = 0, bytes = 0;
        byte tag = 0, sent = 0, received = 0;
        int window = 0;
        const int limit = 4194304;
        fixed (byte* rx = new byte[UsbDriver.PacketSize], data = new byte[limit + 14], transfer = new byte[16392])
        try
        {
            while (!stop.IsCancellationRequested)
            {
                int count = driver.ReadStream(UsbDriver.Screen, rx);
                bool request = count == 8 && rx[4] <= 8;
                bool payload = count >= 4 && rx[4] >= 0xd8 && rx[5] == tag;
                bool startPacket = request && rx[4] <= 1;
                long now = Environment.TickCount64;
                if (state != 0 && ((request && rx[4] is 0 or 5) || now >= deadline))
                {
                    Capture(ref state, null, 0, out _, null);
                    mirrorLive = false;
                }
                if (state == 0 || session != *(int*)rx)
                {
                    if (!startPacket) { Thread.Sleep(1); continue; }
                    if (state == 0) length = bytes = 0;
                    session = *(int*)rx;
                    tag = rx[5];
                    window = rx[6];
                    sent = rx[7];
                    offset = 0;
                    blocked = 0;
                }
                if (startPacket) received = rx[7];
                if (request || payload) deadline = now + 4000;
                if (deadline - now <= 3200)
                {
                    blocked = 0;
                    Thread.Sleep(5);
                    continue;
                }
                if (length == 0 || request)
                {
                    int hr = Capture(ref state, data + 14, length == 0 ? limit : 0, out int frame, request ? rx + 4 : null, mirrorRate);
                    Marshal.ThrowExceptionForHR(hr);
                    if (frame == -1) { deadline = 0; continue; }
                    if (frame > 0) length = frame + 4;
                }
                if (payload || (bytes == 0 && length == 0))
                {
                    int size = MirrorTransfer(state, payload ? rx + 4 : null, count, bytes == 0 ? transfer + 8 : null);
                    if (size > 0) bytes = size;
                }
                if (length != 0 || bytes != 0)
                {
                    if (window != 0 && unchecked((byte)(sent - received)) >= window)
                    {
                        Thread.Sleep(1);
                        continue;
                    }
                    bool video = length != 0;
                    int chunk = video ? Math.Min(16381, length - offset) : bytes;
                    if (video && (chunk + 2) % 512 == 0) chunk--;
                    byte* tx = video ? data + offset : transfer;
                    if (video) tx[8] = (byte)(0xd0 | (offset == 0 ? 1 : 0) | (offset + chunk == length ? 2 : 0));
                    tx[9] = tag;
                    if (driver.WriteStream(UsbDriver.Screen, tx, video ? chunk + 2 : chunk, session))
                    {
                        blocked = 0;
                        sent = unchecked((byte)(sent + 1));
                        if (!video) bytes = 0;
                        else if ((offset += chunk) == length)
                        {
                            mirrorLive = true;
                            offset = length = 0;
                        }
                        continue;
                    }
                    if (blocked == 0) blocked = now;
                    else if (now - blocked >= 1000 && !stop.IsCancellationRequested)
                    {
                        driver.Select(UsbDriver.Screen | 18);
                        blocked = 0;
                        session = -1;
                        deadline = now + 2000;
                    }
                }
                if (!request && !payload) Thread.Sleep(1);
            }
        }
        finally
        {
            Capture(ref state, null, 0, out _, null);
            mirrorLive = false;
        }
    }
}
