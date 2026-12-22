using System.Runtime.InteropServices.WindowsRuntime;
using Windows.Graphics.Imaging;
using Windows.Media.Capture;
using Windows.Media.Capture.Frames;
using Windows.Media.MediaProperties;

namespace USB.App;

public sealed partial class MainWindow
{
    private static readonly string[] Sensors = ["IMX471", "IMX906", "IMX355", "OV02B10"];
    private volatile int lens;
    private volatile bool cameraLive;

    private async Task ShareCamera(CancellationToken stop)
    {
        byte[] data = new byte[9 + 640 * 480 * 3 / 2];
        var groups = await MediaFrameSourceGroup.FindAllAsync();
        while (!stop.IsCancellationRequested)
        {
            int session = await Task.Run(() => WaitForCamera(data, stop));
            while (session != 0 && !stop.IsCancellationRequested)
            {
                int index = lens;
                var group = groups.FirstOrDefault(g => g.DisplayName.Contains(Sensors[index]))
                    ?? throw new InvalidOperationException(Text("未找到相机", "Camera unavailable"));
                session = await Capture(group, index, data, session, stop);
            }
        }
    }

    private async Task<int> Capture(MediaFrameSourceGroup group, int index, byte[] data, int session, CancellationToken stop)
    {
        using var capture = new MediaCapture();
        await capture.InitializeAsync(new MediaCaptureInitializationSettings
        {
            SourceGroup = group,
            StreamingCaptureMode = StreamingCaptureMode.Video,
            MemoryPreference = MediaCaptureMemoryPreference.Cpu
        });
        if (stop.IsCancellationRequested) return 0;
        var source = capture.FrameSources.Values.FirstOrDefault(s => s.Info.SourceKind == MediaFrameSourceKind.Color &&
            s.Info.MediaStreamType == MediaStreamType.VideoPreview)
            ?? throw new InvalidOperationException(Text("无彩色预览流", "Color preview unavailable"));
        using var ready = new AutoResetEvent(false);
        using var reader = await capture.CreateFrameReaderAsync(source, MediaEncodingSubtypes.Nv12,
            new BitmapSize { Width = 640, Height = 480 });
        reader.FrameArrived += (_, _) => ready.Set();
        if (await reader.StartAsync() != MediaFrameReaderStartStatus.Success)
            throw new InvalidOperationException(Text("无法启动摄像头", "Cannot start camera"));
        using var cancel = stop.Register(() => ready.Set());
        cameraLive = true;
        try { return await Task.Run(() => StreamCamera(reader, ready, index, data, session, stop)); }
        finally { cameraLive = false; await reader.StopAsync(); }
    }

    private unsafe int WaitForCamera(byte[] data, CancellationToken stop)
    {
        long end = Environment.TickCount64 + 600;
        fixed (byte* p = data)
        {
            while (!stop.IsCancellationRequested && (!cameraLive || Environment.TickCount64 < end))
            {
                int count = driver.ReadStream(p, 65540);
                if (count == 1 && p[4] == 1) return *(int*)p;
                if (cameraLive && (count != 0 || *(int*)p == 0)) break;
                Thread.Sleep(cameraLive ? 1 : 30);
            }
        }
        return 0;
    }

    private unsafe int StreamCamera(MediaFrameReader reader, AutoResetEvent ready, int index, byte[] data, int session, CancellationToken stop)
    {
        int chunk = (data.Length - 9) / 8;
        var buffer = data.AsBuffer(9, data.Length - 9);
        fixed (byte* p = data)
        {
            while (!stop.IsCancellationRequested && ready.WaitOne(1500))
            {
                if (stop.IsCancellationRequested) break;
                using var frame = reader.TryAcquireLatestFrame();
                using var image = frame?.VideoMediaFrame?.SoftwareBitmap;
                if (image == null) continue;
                image.CopyToBuffer(buffer);
                long end = Environment.TickCount64 + 600;
                for (byte i = 0; i < 8; i++)
                {
                    byte* tx = p + i * chunk;
                    *(int*)tx = 14;
                    *(int*)(tx + 4) = session;
                    tx[8] = i;
                    if (!driver.SendStream(tx, chunk + 9, end, stop)) return 0;
                }
                int next = WaitForCamera(data, stop);
                if (next != session || index != lens) return next;
            }
        }
        return 0;
    }
}
