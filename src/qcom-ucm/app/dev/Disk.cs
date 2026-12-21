using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

namespace USB.App;

internal sealed class Disk : UsbPort
{
    private const string Root = @"SYSTEM\CurrentControlSet\Control\USBFN";
    private readonly List<Lun> units = [];
    public string Volumes { get; }
    public string? Error => worker.Exception?.GetBaseException().Message;
    public bool Online { get; private set; }

    public static void Configure(bool disk)
    {
        using var root = Registry.LocalMachine.OpenSubKey(Root, true)!;
        using var usb = root.OpenSubKey(@"Interfaces\GenericUsbFn", true)!;
        using var config = root.OpenSubKey(@"Configurations\Default", true)!;
        if (disk)
        {
            usb.SetValue("DefaultDescriptor", usb.GetValue("InterfaceDescriptor")!);
            usb.SetValue("DefaultProperties", usb.GetValue("MSOSExtendedPropertyDescriptor")!);
            config.SetValue("DefaultCompat", config.GetValue("MSOSCompatIdDescriptor")!);
            config.SetValue("InterfaceList", new[] { "GenericUsbFn" });
            config.DeleteValue("MSOSCompatIdDescriptor");
            usb.DeleteValue("MSOSExtendedPropertyDescriptor");
            usb.SetValue("InterfaceDescriptor", new byte[] {9,4,0,0,2,8,6,80,0,7,5,1,2,0,2,0,7,5,129,2,0,2,0});
            root.SetValue("idProduct", 0x8751);
        }
        else if (usb.GetValue("DefaultDescriptor") is byte[] descriptor)
        {
            usb.SetValue("InterfaceDescriptor", descriptor);
            if (usb.GetValue("DefaultProperties") is byte[] properties)
                usb.SetValue("MSOSExtendedPropertyDescriptor", properties);
            root.SetValue("idProduct", 0x8750);
            config.SetValue("InterfaceList", new[] { "GenericUsbFn", "MTP" });
            if (config.GetValue("DefaultCompat") is byte[] compat)
                config.SetValue("MSOSCompatIdDescriptor", compat);
            config.DeleteValue("DefaultCompat", false);
            usb.DeleteValue("DefaultProperties", false);
            usb.DeleteValue("DefaultDescriptor");
        }
    }

    public Disk(string[] paths, int mode, long size)
    {
        try
        {
            foreach (string path in paths) units.Add(new Lun(path, mode, size));
            Volumes = mode == 3 ? string.Join("   ", units.Select((unit, i) => paths[i] + (unit.ReadOnly ? " RO" : " RW"))) : "";
            Configure(true);
            worker = Task.Run(Serve);
        }
        catch
        {
            Close();
            throw;
        }
    }

    private void Close()
    {
        foreach (var unit in units) unit.Media.Dispose();
        Configure(false);
    }

    private void Serve()
    {
        try
        {
            while (!stop.IsCancellationRequested)
            {
                foreach (var unit in units) unit.Reset();
                Connect(Session);
                Online = false;
                if (stop.Token.WaitHandle.WaitOne(250)) break;
            }
        }
        finally
        {
            Close();
        }
    }

    private unsafe void Session(SafeFileHandle file, uint input, uint output)
    {
        using var reset = new ManualResetEvent(false);
        using var ready = new ManualResetEvent(false);
        using var end = CancellationTokenSource.CreateLinkedTokenSource(stop.Token);
        var bus = Task.Run(() =>
        {
            using var done = new ManualResetEvent(false);
            WaitHandle[] waits = [done, end.Token.WaitHandle];
            byte* ev = stackalloc byte[12];
            uint control = 0;
            byte lun = (byte)(units.Count - 1);
            while (!end.IsCancellationRequested && Io(file, waits, 0x22c036, null, ev, 12) >= 0)
            {
                switch (*ev)
                {
                    case 7: ready.Set(); break;
                    case 6:
                        if (ev[5] == 254 && ev[4] == 161)
                        {
                            if (Io(file, waits, 0x22c00d, &control, &lun, 1) < 0 ||
                                Io(file, waits, 0x22c01c, null, null, 0) < 0) return;
                        }
                        else
                        {
                            reset.Set();
                            if (Io(file, waits, 0x22c018, null, null, 0) < 0) return;
                        }
                        break;
                    case 2: case 8: ready.Reset(); reset.Set(); break;
                    case 3: case 10: return;
                }
            }
        });
        var cancel = bus.ContinueWith(_ => end.Cancel(), TaskContinuationOptions.ExecuteSynchronously);
        try
        {
            using var done = new ManualResetEvent(false);
            WaitHandle[] waits = [done, end.Token.WaitHandle, reset];
            WaitHandle[] start = [end.Token.WaitHandle, ready];
            var data = new byte[65536];
            var cbw = new byte[512];
            while (WaitHandle.WaitAny(start) == 1)
            {
                reset.Reset();
                if (!ready.WaitOne(0)) continue;
                int Transfer(bool send, Span<byte> buffer, bool shortPacket = false)
                {
                    uint pipe = send ? input : output;
                    fixed (byte* p = buffer)
                        return Io(file, waits, send ? shortPacket ? 0x22c011u : 0x22c00du : 0x22c016u, &pipe, p, buffer.Length);
                }
                int n = Transfer(false, cbw);
                if (reset.WaitOne(0)) continue;
                if (n != 31 || !cbw.AsSpan(0, 4).SequenceEqual("USBC"u8) || cbw[14] is 0 or > 16) break;
                Online = true;
                int index = cbw[13];
                if (!units[index < units.Count ? index : 0].Command(cbw, data, Transfer, units.Count) && !reset.WaitOne(0)) break;
            }
        }
        finally
        {
            end.Cancel();
            cancel.GetAwaiter().GetResult();
            bus.GetAwaiter().GetResult();
        }
    }
}
