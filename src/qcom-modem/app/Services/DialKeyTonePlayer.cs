using System.Runtime.InteropServices;
using Modem.Core.Audio;
namespace Modem.App.Services;
internal sealed class DialKeyTonePlayer : IDisposable
{
    private readonly Dictionary<char, byte[]> _tones = [];
    private IntPtr _device, _buffer, _header;
    private static readonly int HeaderSize = Marshal.SizeOf<WaveHeader>();
    public void Play(char key)
    {
        if (!_tones.TryGetValue(key, out var wave))
        {
            if (DtmfTone.Create(key) is not { } generated) return;
            _tones.Add(key, wave = generated);
        }
        if (_device == IntPtr.Zero && !Open(wave.Length - 44)) return;
        Stop();
        Marshal.Copy(wave, 44, _buffer, wave.Length - 44);
        if (waveOutWrite(_device, _header, HeaderSize) != 0) Dispose();
    }
    private bool Open(int length)
    {
        var format = new WaveFormat { Tag = 1, Channels = 1, SampleRate = 48000, BytesPerSecond = 96000, BlockAlign = 2, BitsPerSample = 16 };
        if (waveOutOpen(out _device, uint.MaxValue, ref format, IntPtr.Zero, IntPtr.Zero, 0) != 0) return false;
        _buffer = Marshal.AllocHGlobal(length);
        _header = Marshal.AllocHGlobal(HeaderSize);
        Marshal.StructureToPtr(new WaveHeader { Data = _buffer, Length = (uint)length }, _header, false);
        if (waveOutPrepareHeader(_device, _header, HeaderSize) != 0) { Dispose(); return false; }
        waveOutSetVolume(_device, 0x7FFF7FFF);
        return true;
    }
    public void Stop()
    {
        if (_device != IntPtr.Zero) waveOutReset(_device);
    }
    public void Dispose()
    {
        Stop();
        if (_device != IntPtr.Zero)
        {
            if (_header != IntPtr.Zero) waveOutUnprepareHeader(_device, _header, HeaderSize);
            waveOutClose(_device);
        }
        Marshal.FreeHGlobal(_header);
        Marshal.FreeHGlobal(_buffer);
        _device = _buffer = _header = IntPtr.Zero;
        _tones.Clear();
    }
    [StructLayout(LayoutKind.Sequential, Pack = 2)]
    private struct WaveFormat
    {
        public ushort Tag, Channels;
        public uint SampleRate, BytesPerSecond;
        public ushort BlockAlign, BitsPerSample, ExtraSize;
    }
    [StructLayout(LayoutKind.Sequential)]
    private struct WaveHeader
    {
        public IntPtr Data;
        public uint Length, BytesRecorded;
        public UIntPtr User;
        public uint Flags, Loops;
        public IntPtr Next;
        public UIntPtr Reserved;
    }
    [DllImport("winmm.dll")]
    private static extern uint waveOutOpen(out IntPtr device, uint id, ref WaveFormat format, IntPtr callback, IntPtr instance, uint flags);
    [DllImport("winmm.dll")]
    private static extern uint waveOutPrepareHeader(IntPtr device, IntPtr header, int size);
    [DllImport("winmm.dll")]
    private static extern uint waveOutWrite(IntPtr device, IntPtr header, int size);
    [DllImport("winmm.dll")]
    private static extern uint waveOutReset(IntPtr device);
    [DllImport("winmm.dll")]
    private static extern uint waveOutUnprepareHeader(IntPtr device, IntPtr header, int size);
    [DllImport("winmm.dll")]
    private static extern uint waveOutClose(IntPtr device);
    [DllImport("winmm.dll")]
    private static extern uint waveOutSetVolume(IntPtr device, uint volume);
}
