using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;
namespace Modem.App.Services;
public sealed record CallRecordingResult(string? Path, string? Error);
public sealed class CallRecordingService
{
    private const uint ControlIoctl = 0x002260d4, ReadIoctl = 0x002260d8;
    private readonly SemaphoreSlim _gate = new(1);
    private CancellationTokenSource? _cancel;
    private Task? _worker;
    private long _bytes;
    public bool IsRecording => _worker is { IsCompleted: false };
    public TimeSpan Duration => TimeSpan.FromSeconds(Interlocked.Read(ref _bytes) / 192000d);
    public event Action<CallRecordingResult>? Completed;
    public static string DirectoryPath => System.IO.Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.MyMusic), "通信", "通话录音");
    public async Task StartAsync(string peer)
    {
        await _gate.WaitAsync();
        try
        {
            if (IsRecording) return;
            Directory.CreateDirectory(DirectoryPath);
            string number = string.Concat(peer.Where(c => char.IsDigit(c) || c == '+'));
            string name = $"{(number.Length == 0 ? "未知号码" : number[..Math.Min(number.Length, 32)])}_{DateTime.Now:yyyy-MM-dd_HH-mm-ss}";
            string path = System.IO.Path.Combine(DirectoryPath, name + ".wav");
            for (int suffix = 2; File.Exists(path); suffix++)
                path = System.IO.Path.Combine(DirectoryPath, $"{name}_{suffix}.wav");
            var device = CreateFile(@"\\.\QcomCallRecording", 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
            if (device.IsInvalid)
            {
                int error = Marshal.GetLastWin32Error();
                device.Dispose();
                throw new IOException(error switch
                {
                    2 or 3 => "未找到通话录音接口，请更新音频驱动",
                    5 => "通话录音接口访问被拒绝，请更新音频驱动",
                    _ => $"无法连接通话音频（{error}）：{new Win32Exception(error).Message}"
                });
            }
            FileStream? file = null;
            try
            {
                file = new FileStream(path, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.Read);
                WriteHeader(file, 0);
                await Task.Run(() =>
                {
                    var state = Control(device, true);
                    if (state.Active == 0 || state.Status < 0) throw DriverError(state.Status);
                });
                Interlocked.Exchange(ref _bytes, 0);
                _cancel?.Dispose();
                _cancel = new CancellationTokenSource();
                var output = file;
                _worker = Task.Run(() => CaptureAsync(device, output, path, _cancel.Token));
            }
            catch
            {
                device.Dispose();
                file?.Dispose();
                if (file is not null) File.Delete(path);
                throw;
            }
        }
        finally { _gate.Release(); }
    }
    public async Task StopAsync()
    {
        await _gate.WaitAsync();
        try
        {
            _cancel?.Cancel();
            if (_worker is not null) await _worker;
            _worker = null;
        }
        finally { _gate.Release(); }
    }
    private async Task CaptureAsync(SafeFileHandle device, FileStream file, string path, CancellationToken cancellation)
    {
        string? error = null;
        long checkpoint = 0;
        var buffer = new byte[16 + 16384];
        try
        {
            while (!cancellation.IsCancellationRequested)
            {
                var state = Read(device, buffer);
                await AppendAsync(state);
                if (state.Status < 0) throw DriverError(state.Status);
                if (state.Active == 0) break;
                await Task.Delay(40, cancellation);
            }
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { }
        catch (Exception e) { error = e.Message; }
        finally
        {
            try
            {
                Control(device, false);
                while (true)
                {
                    var state = Read(device, buffer);
                    if (state.Bytes == 0) break;
                    await AppendAsync(state);
                }
            }
            catch (Exception e) { error ??= e.Message; }
            finally { device.Dispose(); }
            try { WriteHeader(file, checked((uint)_bytes)); await file.FlushAsync(); }
            catch (Exception e) { error ??= "录音保存失败：" + e.Message; }
            try { await file.DisposeAsync(); }
            catch (Exception e) { error ??= "录音保存失败：" + e.Message; }
            if (_bytes == 0)
            {
                try { File.Delete(path); }
                catch (Exception e) { error ??= "无法删除空录音：" + e.Message; }
                path = "";
                error ??= "未收到通话音频，录音未保存";
            }
            Completed?.Invoke(new CallRecordingResult(path.Length == 0 ? null : path, error));
        }
        async Task AppendAsync(RecordState state)
        {
            if (state.Bytes == 0) return;
            if (_bytes + state.Bytes > uint.MaxValue - 36) throw new IOException("录音已达到 WAV 文件大小上限");
            await file.WriteAsync(buffer.AsMemory(16, (int)state.Bytes));
            Interlocked.Add(ref _bytes, state.Bytes);
            if (_bytes - checkpoint >= 192000)
            {
                WriteHeader(file, (uint)_bytes);
                await file.FlushAsync();
                checkpoint = _bytes;
            }
        }
    }
    private static RecordState Control(SafeFileHandle device, bool active)
    {
        var output = new byte[16];
        var input = BitConverter.GetBytes(active ? 1u : 0u);
        if (!DeviceIoControl(device, ControlIoctl, input, 4, output, 16, out uint returned, IntPtr.Zero))
            throw IoError();
        return Parse(output, returned);
    }
    private static RecordState Read(SafeFileHandle device, byte[] buffer)
    {
        if (!DeviceIoControl(device, ReadIoctl, null, 0, buffer, (uint)buffer.Length, out uint returned, IntPtr.Zero))
            throw IoError();
        return Parse(buffer, returned);
    }
    private static RecordState Parse(byte[] data, uint returned)
    {
        if (returned < 16 || BitConverter.ToUInt32(data, 0) != 1) throw new IOException("通话录音驱动版本不匹配");
        var state = new RecordState(BitConverter.ToUInt32(data, 4), BitConverter.ToInt32(data, 8), BitConverter.ToUInt32(data, 12));
        if (state.Bytes > returned - 16 || (state.Bytes & 3) != 0) throw new IOException("通话音频数据格式错误");
        return state;
    }
    private static IOException IoError()
    {
        int error = Marshal.GetLastWin32Error();
        return new IOException(error switch
        {
            1 or 50 => "当前音频驱动不支持通话录音，请更新驱动",
            21 => "通话音频尚未就绪，请接通后重试",
            32 or 170 => "通话录音正在被其他程序使用",
            _ => "无法读取通话音频：" + new Win32Exception(error).Message
        }, new Win32Exception(error));
    }
    private static IOException DriverError(int status) => new(status switch
    {
        unchecked((int)0xc000003c) or unchecked((int)0x80000005) => "音频读取过慢，录音已停止",
        unchecked((int)0xc00000a3) => "未收到通话音频，录音已停止",
        _ => $"通话录音音频通路失败（{status:X8}）"
    });
    internal static void WriteHeader(Stream stream, uint bytes)
    {
        long position = stream.Position;
        stream.Position = 0;
        using var writer = new BinaryWriter(stream, Encoding.ASCII, leaveOpen: true);
        writer.Write("RIFF"u8); writer.Write(bytes + 36); writer.Write("WAVEfmt "u8);
        writer.Write(16u); writer.Write((ushort)1); writer.Write((ushort)2);
        writer.Write(48000u); writer.Write(192000u); writer.Write((ushort)4); writer.Write((ushort)16);
        writer.Write("data"u8); writer.Write(bytes);
        stream.Position = Math.Max(44, position);
    }
    private readonly record struct RecordState(uint Active, int Status, uint Bytes);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(SafeFileHandle device, uint code, byte[]? input, uint inputBytes,
        byte[] output, uint outputBytes, out uint returned, IntPtr overlapped);
}
