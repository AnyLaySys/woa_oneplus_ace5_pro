using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text.RegularExpressions;

namespace Emulation.App;

internal static class WslgSession
{
    internal static async Task ConnectAsync(string wsl, string distro, string runtime, CancellationToken cancellation)
    {
        using var session = new Mutex(false, @"Local\GunyahWSLg", out bool created);
        if (!created)
            throw new InvalidOperationException("WSLg is already running.");

        var startGuest = new ProcessStartInfo(wsl)
        {
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            ArgumentList =
            {
                "--distribution", distro, "--cd", "/", "--exec", "/usr/bin/test",
                "-S", "/mnt/wslg/runtime-dir/wayland-0"
            }
        };
        startGuest.Environment["WSL_UTF8"] = "1";
        using var guest = Process.Start(startGuest)!;
        Task<string> output = guest.StandardOutput.ReadToEndAsync(cancellation);
        Task<string> errors = guest.StandardError.ReadToEndAsync(cancellation);
        using var startup = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        startup.CancelAfter(TimeSpan.FromSeconds(45));
        await guest.WaitForExitAsync(startup.Token);
        if (guest.ExitCode != 0)
        {
            string error = (await errors).Trim();
            if (error.Length == 0)
                error = (await output).Trim();
            throw new InvalidOperationException(error.Length == 0 ? "The WSLg compositor did not start." : error);
        }
        string endpoint = await GetEndpointAsync(runtime, startup.Token);
        using var listener = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
        listener.ExclusiveAddressUse = true;
        listener.Bind(new IPEndPoint(IPAddress.Loopback, 0));
        listener.Listen(1);
        int port = ((IPEndPoint)listener.LocalEndPoint!).Port;

        string settings = Path.Combine(Path.GetTempPath(), $"WSLg-{Guid.NewGuid():N}.rdp");
        try
        {
            File.WriteAllLines(settings,
            [
                $"full address:s:127.0.0.1:{port}",
                "authentication level:i:0",
                "enablecredsspsupport:i:0",
                "negotiate security layer:i:0",
                "disableconnectionsharing:i:1",
                "remoteapplicationmode:i:1",
                "remoteapplicationprogram:s:dummy-entry",
                "remoteapplicationname:s:WSLg",
                "disabletouchremoting:i:1",
                "session bpp:i:32"
            ]);

            var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "mstsc.exe"))
            {
                ArgumentList = { "/wslg", "/silent", settings }
            };
            using var process = Process.Start(start)!;
            using var stop = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
            Task exit = process.WaitForExitAsync(cancellation);
            try
            {
                Task relay = RelayAsync(listener, endpoint, stop.Token);
                if (await Task.WhenAny(relay, exit) == relay)
                    await relay;
                else
                {
                    stop.Cancel();
                    await relay;
                }
            }
            catch (OperationCanceledException) when (stop.IsCancellationRequested)
            {
            }
            finally
            {
                if (!process.HasExited)
                    process.Kill();
            }
        }
        finally
        {
            File.Delete(settings);
        }
    }

    private static async Task<string> GetEndpointAsync(string runtime, CancellationToken cancellation)
    {
        var query = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe"))
        {
            CreateNoWindow = true,
            UseShellExecute = false,
            RedirectStandardOutput = true,
            StandardOutputEncoding = System.Text.Encoding.UTF8,
            ArgumentList =
            {
                "-NoProfile", "-NonInteractive", "-Command",
                "[Console]::OutputEncoding=[Text.Encoding]::UTF8; " +
                "Get-CimInstance Win32_Process -Filter \"Name='qemu-system-aarch64.exe'\" | " +
                "Where-Object ExecutablePath -eq $env:WOA_VMM | Select-Object -ExpandProperty CommandLine"
            }
        };
        query.Environment["WOA_VMM"] = Path.Combine(runtime, "qemu-system-aarch64.exe");
        using var process = Process.Start(query)!;
        while (await process.StandardOutput.ReadLineAsync(cancellation) is string line)
        {
            var match = Regex.Match(line, "-vsock-unix \"([^\"]+)\"");
            if (!match.Success)
                continue;

            string path = match.Groups[1].Value;
            if (string.Equals(Path.GetDirectoryName(path), runtime, StringComparison.OrdinalIgnoreCase) &&
                Guid.TryParseExact(Path.GetFileName(path), "B", out _))
                return path + ".out";
        }

        throw new InvalidOperationException("The Gunyah WSLg socket was not found.");
    }

    private static async Task RelayAsync(Socket listener, string endpoint, CancellationToken cancellation)
    {
        using var local = await listener.AcceptAsync(cancellation);
        listener.Dispose();

        using var guest = new Socket(AddressFamily.Unix, SocketType.Stream, ProtocolType.Unspecified);
        await guest.ConnectAsync(new UnixDomainSocketEndPoint(endpoint), cancellation);
        using var clientStream = new NetworkStream(local);
        using var guestStream = new NetworkStream(guest);
        await guestStream.WriteAsync(new byte[] { 1, 0, 0, 0 }, cancellation);

        using var transfer = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        Task upload = clientStream.CopyToAsync(guestStream, transfer.Token);
        Task download = guestStream.CopyToAsync(clientStream, transfer.Token);
        await Task.WhenAny(upload, download);
        transfer.Cancel();
        try
        {
            await Task.WhenAll(upload, download);
        }
        catch (OperationCanceledException) when (!cancellation.IsCancellationRequested)
        {
        }
    }
}
