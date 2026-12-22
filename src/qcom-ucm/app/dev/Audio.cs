using System.Runtime.InteropServices;

namespace USB.App;

public sealed partial class MainWindow
{
    private volatile int audio, audioLive;

    [DllImport("UsbDevice.dll")]
    private static extern unsafe int Audio(byte* play, byte* record);

    private unsafe void ShareAudio(CancellationToken stop)
    {
        long deadline = 0;
        fixed (byte* data = new byte[65540])
        try
        {
            while (!stop.IsCancellationRequested)
            {
                int size = driver.ReadStream(data, 65540);
                if (size != 1921 || (data[4] & 0xfc) != 0xa0)
                {
                    if (audioLive != 0 && Environment.TickCount64 >= deadline)
                    {
                        Audio(null, null);
                        audioLive = 0;
                    }
                    Thread.Sleep(audioLive == 0 ? 10 : 1);
                    continue;
                }
                int request = data[4];
                int active = audio & request;
                int session = *(int*)data;
                int error = Audio((active & 1) != 0 ? data + 5 : null, (active & 2) != 0 ? data + 8 : null);
                if (error != 0) throw new InvalidOperationException(Text($"音频设备错误 {error}", $"Audio device error {error}"));
                audioLive = active;
                deadline = Environment.TickCount64 + 250;
                if ((request & 2) == 0) continue;
                if ((active & 2) == 0) new Span<byte>(data + 8, 960).Clear();
                *(int*)data = 14;
                *(int*)(data + 4) = session;
                driver.SendStream(data, 968, deadline, stop);
            }
        }
        finally
        {
            Audio(null, null);
            audioLive = 0;
        }
    }
}
