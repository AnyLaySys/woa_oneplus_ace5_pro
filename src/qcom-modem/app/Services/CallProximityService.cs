using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.Win32.SafeHandles;
using Windows.Devices.Enumeration;
using Windows.Devices.Sensors;
namespace Modem.App.Services;
internal sealed class CallProximityService(DispatcherQueue dispatcher) : IDisposable
{
    private ProximitySensor? _sensor;
    private SafeFileHandle? _touch, _display;
    private bool _enabled, _starting, _near, _disposed;
    private int _generation;
    public void Update(bool enabled)
    {
        if (_disposed) return;
        if (_enabled != enabled)
        {
            _enabled = enabled;
            _generation++;
            if (!enabled) Stop();
        }
        if (!enabled) return;
        if (_sensor is null)
        {
            if (!_starting) _ = StartAsync(_generation);
            return;
        }
        try { SetNear(_sensor.GetCurrentReading()?.IsDetected == true); }
        catch (Exception ex) when (ex is COMException or UnauthorizedAccessException) { Stop(); }
    }
    private async Task StartAsync(int generation)
    {
        _starting = true;
        try
        {
            var devices = await DeviceInformation.FindAllAsync(ProximitySensor.GetDeviceSelector());
            if (_disposed || !_enabled || generation != _generation) return;
            var sensor = devices.Select(device => ProximitySensor.FromId(device.Id)).FirstOrDefault(value => value is not null);
            if (sensor is null) return;
            var touch = CreateFileW(@"\\.\SynaTouchGuard", 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
            if (touch.IsInvalid) { touch.Dispose(); return; }
            var display = CreateFileW(@"\\.\QcomGpu", 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
            if (display.IsInvalid) { display.Dispose(); touch.Dispose(); return; }
            _sensor = sensor;
            _touch = touch;
            _display = display;
            sensor.ReadingChanged += OnReadingChanged;
            SetThreadExecutionState(0x80000003);
            SetNear(sensor.GetCurrentReading()?.IsDetected == true);
        }
        catch (Exception ex) when (ex is COMException or UnauthorizedAccessException) { Stop(); }
        finally { _starting = false; }
    }
    private void OnReadingChanged(ProximitySensor sender, ProximitySensorReadingChangedEventArgs args) =>
        dispatcher.TryEnqueue(() => { if (_enabled && ReferenceEquals(sender, _sensor)) SetNear(args.Reading.IsDetected); });
    private void SetNear(bool near)
    {
        if (_near == near) return;
        _near = near;
        uint value = near ? 1u : 0u;
        if (_touch is null || _display is null ||
            !DeviceIoControl(_touch, 0x2260C0, ref value, sizeof(uint), IntPtr.Zero, 0, out _, IntPtr.Zero) ||
            !DeviceIoControl(_display, 0x226080, ref value, sizeof(uint), IntPtr.Zero, 0, out _, IntPtr.Zero))
            Stop();
    }
    private void Stop()
    {
        if (_sensor is { } sensor)
        {
            _sensor = null;
            try { sensor.ReadingChanged -= OnReadingChanged; }
            catch (COMException) { }
        }
        _near = false;
        _display?.Dispose();
        _touch?.Dispose();
        _touch = _display = null;
        SetThreadExecutionState(0x80000000);
    }
    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        Stop();
    }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);
    [DllImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(SafeFileHandle device, uint code, ref uint input, int inputSize, IntPtr output, int outputSize, out uint returned, IntPtr overlapped);
    [DllImport("kernel32.dll")]
    private static extern uint SetThreadExecutionState(uint flags);
}
