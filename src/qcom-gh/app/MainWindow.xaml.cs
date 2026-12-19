using System.Security.Cryptography;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.Windows.Storage.Pickers;
using Microsoft.Win32;
using Windows.Graphics;
using Windows.Networking.Connectivity;

namespace Emulation.App;

public sealed record Distro(Guid Id, string Name, string? Disk);

public sealed partial class MainWindow : Window
{
    private const string MemoryKey = @"HKEY_LOCAL_MACHINE\SOFTWARE\Emulation";
    private const string Registrations = @"Software\Microsoft\Windows\CurrentVersion\Lxss";
    private static readonly string WslExe = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "WSL", "wsl.exe");
    private static readonly string Gunyah = Path.Combine(Path.GetDirectoryName(WslExe)!, "Gunyah");
    private static readonly string InstallRoot = Path.Combine(Gunyah, "Distros");
    private readonly bool chinese = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    private int memoryMiB;
    private bool busy;
    private readonly CancellationTokenSource windowLifetime = new();
    private bool wslgRunning;
    private static readonly string Setup = Path.Combine(AppContext.BaseDirectory, "WSL", "Install.ps1");
    private bool needsSetup;
    private bool installed;

    private bool RefreshInstallation()
    {
        bool available = File.Exists(WslExe) && File.Exists(Path.Combine(Path.GetDirectoryName(WslExe)!, "wslservice.exe"));
        if (!available || !installed)
        {
            installed = available;
            needsSetup = installed && File.Exists(Setup) && !Ready();
            DownloadCard.Visibility = installed ? Visibility.Collapsed : Visibility.Visible;
            DistroCard.Visibility = MemoryCard.Visibility = StopButton.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
        }
        return installed;
    }

    private static bool Ready()
    {
        var service = Path.Combine(Path.GetDirectoryName(WslExe)!, "wslservice.exe");
        var bundledService = Path.Combine(Path.GetDirectoryName(Setup)!, "wslservice.exe");
        if (!File.Exists(service) || !File.Exists(bundledService) || !File.Exists(Path.Combine(Gunyah, "kernel")))
            return false;
        using var installed = File.OpenRead(service);
        using var bundled = File.OpenRead(bundledService);
        return SHA256.HashData(installed).SequenceEqual(SHA256.HashData(bundled));
    }

    public MainWindow()
    {
        InitializeComponent();
        Title = TitleLabel.Text = Text("仿真", "Emulation");
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico"));
        var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary).WorkArea;
        double scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
        int width = Math.Min((int)(510 * scale), area.Width);
        int height = Math.Min((int)(590 * scale), area.Height);
        AppWindow.MoveAndResize(new RectInt32(area.X + (area.Width - width) / 2, area.Y + (area.Height - height) / 2, width, height));

        DownloadTitle.Text = Text("请先安装 WSL", "Install WSL first");
        DownloadHint.Text = Text("下载并运行微软官方 ARM64 安装包。安装完成后，回到仿真继续配置。",
            "Run the official Microsoft ARM64 installer, then return here to continue.");
        DownloadWsl.Content = Text("下载 WSL 3.0.5 ARM64（MSI）", "Download WSL 3.0.5 ARM64 (MSI)");
        ReleasePage.Content = Text("在 GitHub 查看微软官方发布页", "View the Microsoft release on GitHub");
        DistroTitle.Text = Text("WSL 2 发行版", "WSL 2 distributions");
        AutomationProperties.SetName(Distros, DistroTitle.Text);
        EmptyDistros.Text = Text("尚无已安装的发行版", "No distributions installed");
        StartLabel.Text = Text("启动", "Launch");
        DeleteLabel.Text = Text("删除", "Delete");
        StopButton.Content = Text("关闭 WSL", "Shut down WSL");
        MemoryTitle.Text = Text("虚拟机内存", "Virtual machine memory");
        MemoryHint.Text = Text("256–4096 MiB，建议至少 1024 MiB。关闭 WSL 后，下次启动时生效。",
            "256–4096 MiB. At least 1024 MiB recommended. Restart WSL to apply.");
        AutomationProperties.SetName(Memory, MemoryTitle.Text);
        SaveMemoryButton.Content = Text("保存", "Save");
        memoryMiB = Registry.GetValue(MemoryKey, "MemoryMiB", null) is int mib ? mib :
            Registry.GetValue(MemoryKey, "MemoryGiB", null) is int gib and >= 1 and <= 4 ? gib * 1024 : 4096;
        Memory.Text = memoryMiB.ToString(CultureInfo.InvariantCulture);
        RefreshDistros();
        NetworkInformation.NetworkStatusChanged += NetworkChanged;
        Closed += (_, _) =>
        {
            NetworkInformation.NetworkStatusChanged -= NetworkChanged;
            windowLifetime.Cancel();
        };
        if (installed && !needsSetup) _ = ShareNetwork();
        Activated += (_, args) =>
        {
            if (!busy && args.WindowActivationState != WindowActivationState.Deactivated)
                RefreshDistros();
        };
    }

    private string Text(string zh, string en) => chinese ? zh : en;

    private void RefreshDistros(string? selected = null)
    {
        if (!RefreshInstallation()) return;
        selected ??= (Distros.SelectedItem as Distro)?.Name;
        var distros = ReadDistros().Where(distro => distro.Disk is not null).ToArray();
        Distros.ItemsSource = distros;
        Distros.SelectedIndex = distros.Length == 0 ? -1 :
            Math.Max(0, Array.FindIndex(distros, distro => string.Equals(distro.Name, selected, StringComparison.OrdinalIgnoreCase)));
        Distros.Visibility = distros.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        EmptyDistros.Visibility = distros.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
        UpdateControls();
    }

    private static Distro[] ReadDistros()
    {
        var distros = new List<Distro>();
        using var registrations = Registry.CurrentUser.OpenSubKey(Registrations);
        if (registrations is null)
            return [];

        foreach (string key in registrations.GetSubKeyNames())
        {
            if (!Guid.TryParse(key, out Guid id))
                continue;
            using var distro = registrations.OpenSubKey(key);
            if (distro?.GetValue("DistributionName") is not string name)
                continue;
            string? disk = null;
            if (distro.GetValue("State") is 1 && distro.GetValue("Version") is 2 &&
                distro.GetValue("BasePath") is string path &&
                string.Equals(distro.GetValue("VhdFileName", "ext4.vhdx") as string, "ext4.vhdx", StringComparison.OrdinalIgnoreCase))
            {
                if (path.StartsWith(@"\\?\", StringComparison.Ordinal))
                    path = path[4..];
                if (path.Equals(Gunyah, StringComparison.OrdinalIgnoreCase) ||
                    path.Equals(Path.Combine(Gunyah, "Distro"), StringComparison.OrdinalIgnoreCase) ||
                    (string.Equals(Path.GetDirectoryName(path), InstallRoot, StringComparison.OrdinalIgnoreCase) &&
                     Guid.TryParseExact(Path.GetFileName(path), "N", out _)))
                    disk = Path.Combine(path, "ext4.vhdx");
            }
            distros.Add(new Distro(id, name, disk));
        }

        return distros.OrderBy(distro => distro.Name, StringComparer.CurrentCultureIgnoreCase).ToArray();
    }

    private void UpdateControls()
    {
        ImportLabel.Text = needsSetup ? Text("配置 WSL", "Set up WSL") : Text("导入 .wsl", "Import .wsl");
        ImportButton.IsEnabled = !busy;
        Distros.IsEnabled = !busy && !needsSetup;
        StartButton.IsEnabled = DeleteButton.IsEnabled = Distros.IsEnabled && Distros.SelectedItem is Distro;
        WslgButton.IsEnabled = Distros.IsEnabled && !wslgRunning && Distros.SelectedItem is Distro;
        StopButton.IsEnabled = !busy && File.Exists(WslExe);
        Memory.IsEnabled = !busy && !needsSetup;
        SaveMemoryButton.IsEnabled = Memory.IsEnabled && RequestedMiB is int size && size != memoryMiB;
    }

    private int? RequestedMiB => int.TryParse(Memory.Text, NumberStyles.None, CultureInfo.InvariantCulture, out int size)
        && size is >= 256 and <= 4096 ? size : null;

    private void SelectionChanged(object sender, RoutedEventArgs args) => UpdateControls();

    private async void SaveMemory(object sender, RoutedEventArgs args) => await Run(() =>
    {
        if (RequestedMiB is not int size)
            return Task.CompletedTask;
        Registry.SetValue(MemoryKey, "MemoryMiB", size, RegistryValueKind.DWord);
        memoryMiB = size;
        ShowStatus(InfoBarSeverity.Success, Text($"已保存 {size} MiB。重新启动 WSL 后生效。",
            $"{size} MiB saved. Takes effect after restarting WSL."));
        return Task.CompletedTask;
    }, showProgress: false);

    private async void ImportDistro(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        if (needsSetup)
        {
            var confirm = Dialog(Text("启用 Gunyah 仿真？", "Enable Gunyah?"),
                Text("请先关闭 WSL。将备份并替换本机的 WSL 3.0.5 服务，按需安装 TAP 网卡。",
                    "Close WSL first. This backs up and replaces the system WSL 3.0.5 service and installs a TAP adapter if needed."),
                Text("配置", "Set up"));
            if (await confirm.ShowAsync() != ContentDialogResult.Primary)
                return;
            Progress.Visibility = Visibility.Visible;
            await RunScript(Setup);
            if (!Ready())
                throw new InvalidOperationException(Text("配置失败，请检查 WSL 版本。", "Setup failed. Check the WSL version."));
            needsSetup = false;
            await ShareNetwork();
            ShowStatus(InfoBarSeverity.Success, Text("配置完成，请导入 ARM64 发行版。", "Setup complete. Import an ARM64 distribution."));
            return;
        }
        var picker = new FileOpenPicker(AppWindow.Id);
        picker.FileTypeFilter.Add(".wsl");
        var file = await picker.PickSingleFileAsync();
        if (file is null)
            return;

        var nameBox = new TextBox
        {
            Name = "DistroName",
            Header = Text("发行版名称", "Distribution name"),
            Text = Path.GetFileNameWithoutExtension(file.Path),
            MaxLength = 256
        };
        var dialog = Dialog(Text("安装发行版", "Install distribution"), nameBox, Text("安装", "Install"));
        dialog.DefaultButton = ContentDialogButton.Primary;
        dialog.PrimaryButtonClick += (_, click) => click.Cancel = string.IsNullOrWhiteSpace(nameBox.Text);
        if (await dialog.ShowAsync() != ContentDialogResult.Primary)
            return;

        string name = nameBox.Text.Trim();
        if (ReadDistros().Any(distro => string.Equals(distro.Name, name, StringComparison.OrdinalIgnoreCase)))
            throw new InvalidOperationException(Text("已有同名发行版，请换一个名称。", "A distribution with this name already exists. Choose a different name."));
        if (!await PrepareVm())
            return;

        Progress.Visibility = Visibility.Visible;
        string location = Path.Combine(InstallRoot, Guid.NewGuid().ToString("N"));
        await CallWsl("--install", "--from-file", file.Path, "--name", name, "--location", location, "--no-launch");
        RefreshDistros(name);
        if (!string.Equals((Distros.SelectedItem as Distro)?.Name, name, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException(Text("WSL 未登记新的发行版。", "WSL did not register the new distribution."));
        ShowStatus(InfoBarSeverity.Success, Text($"已安装 {name}。", $"{name} installed."));
    }, showProgress: false);

    private async void DeleteDistro(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        if (Distros.SelectedItem is not Distro distro)
            return;

        var dialog = Dialog(Text($"删除 {distro.Name}？", $"Delete {distro.Name}?"),
            Text("此发行版的虚拟磁盘和其中的所有文件将永久删除。",
                "The distribution's virtual disk and all files on it will be permanently deleted."),
            Text("删除发行版", "Delete distribution"));
        if (await dialog.ShowAsync() != ContentDialogResult.Primary || !await PrepareVm())
            return;
        if (!ReadDistros().Contains(distro))
            throw new InvalidOperationException(Text("发行版已变更，请重新选择。", "The distribution changed. Select it again."));

        Progress.Visibility = Visibility.Visible;
        await CallWsl("--unregister", distro.Name);
        RefreshDistros();
        if (File.Exists(distro.Disk))
            throw new IOException(Text("发行版已注销，但 WSL 未能删除虚拟磁盘。", "WSL unregistered the distribution but could not delete its virtual disk."));
        ShowStatus(InfoBarSeverity.Success, Text($"已删除 {distro.Name}。", $"{distro.Name} deleted."));
    }, showProgress: false);

    private ContentDialog Dialog(string title, object content, string action) => new()
    {
        XamlRoot = ((FrameworkElement)Content).XamlRoot,
        Title = title,
        Content = content,
        PrimaryButtonText = action,
        CloseButtonText = Text("取消", "Cancel"),
        DefaultButton = ContentDialogButton.Close
    };

    private async void StartDistro(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        if (Distros.SelectedItem is not Distro distro || !await PrepareVm(distro.Name))
            return;

        var start = new ProcessStartInfo(WslExe) { UseShellExecute = true };
        foreach (string arg in new[] { "--distribution", distro.Name, "--cd", "/" })
            start.ArgumentList.Add(arg);
        using var terminal = Process.Start(start);
    });

    private async void StopWsl(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        if (!await PrepareVm())
            return;
        ShowStatus(InfoBarSeverity.Success, Text("WSL 已关闭。", "WSL shut down."));
    });

    private async void StartWslg(object sender, RoutedEventArgs args)
    {
        Task? connection = null;
        await Run(async () =>
        {
            if (Distros.SelectedItem is not Distro distro || !await PrepareVm(distro.Name))
                return;

            connection = WslgSession.ConnectAsync(WslExe, distro.Name, Gunyah, windowLifetime.Token);
            wslgRunning = true;
            ShowStatus(InfoBarSeverity.Informational, Text(
                "若 Windows 提示确认 RemoteApp，请核对地址为 127.0.0.1 后选择连接。",
                "If Windows prompts for RemoteApp confirmation, verify the address is 127.0.0.1 and select Connect."));
        });

        if (connection is null)
            return;

        try
        {
            await connection;
        }
        catch (Exception error)
        {
            if (!windowLifetime.IsCancellationRequested)
                ShowStatus(InfoBarSeverity.Error, error.Message);
        }
        finally
        {
            wslgRunning = false;
            if (!windowLifetime.IsCancellationRequested)
                UpdateControls();
        }
    }

    private static async Task RunScript(string script)
    {
        using var process = Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe"))
        {
            ArgumentList = { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script },
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardError = true
        })!;
        string error = await process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        if (process.ExitCode != 0)
            throw new InvalidOperationException(string.IsNullOrWhiteSpace(error) ? $"PowerShell {process.ExitCode}" : error.Trim());
    }

    private Task? sharing;
    private int networkChange;

    private void NetworkChanged(object sender) => DispatcherQueue.TryEnqueue(async () =>
    {
        int change = ++networkChange;
        await Task.Delay(1500);
        if (change == networkChange && installed && !needsSetup && !windowLifetime.IsCancellationRequested)
            await ShareNetwork();
    });

    private Task ShareNetwork() => sharing is { IsCompleted: false } ? sharing : sharing = ConfigureNetwork();

    private async Task ConfigureNetwork()
    {
        try
        {
            await RunScript(Path.Combine(AppContext.BaseDirectory, "Share.ps1"));
        }
        catch (Exception error)
        {
            if (!windowLifetime.IsCancellationRequested)
                ShowStatus(InfoBarSeverity.Warning, Text("网络共享失败：", "Network sharing failed: ") + error.Message);
        }
    }

    private async Task<bool> PrepareVm(string? starting = null)
    {
        if (starting is not null) await ShareNetwork();
        string[] running = await GetRunningDistros();
        if (starting is not null && running.Contains(starting, StringComparer.OrdinalIgnoreCase))
            return true;

        if (running.Length > 0)
        {
            var dialog = Dialog(Text("关闭正在运行的 WSL？", "Shut down running WSL distributions?"),
                string.Join(", ", running), Text("关闭并继续", "Shut down and continue"));
            if (await dialog.ShowAsync() != ContentDialogResult.Primary)
                return false;
        }
        await CallWsl("--shutdown");
        return true;
    }

    private static async Task<string[]> GetRunningDistros()
    {
        var names = ReadDistros().Select(distro => distro.Name).ToArray();
        if (names.Length == 0)
            return [];
        string result = await CallWsl("--list", "--running", "--quiet");
        return result.Split('\n', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries)
            .Intersect(names, StringComparer.OrdinalIgnoreCase).ToArray();
    }

    private async Task Run(Func<Task> operation, bool showProgress = true)
    {
        if (busy || !RefreshInstallation())
            return;
        busy = true;
        Status.IsOpen = false;
        Progress.Visibility = showProgress ? Visibility.Visible : Visibility.Collapsed;
        UpdateControls();
        try
        {
            await operation();
        }
        catch (Exception error)
        {
            if (RefreshInstallation()) ShowStatus(InfoBarSeverity.Error, error.Message);
        }
        finally
        {
            Progress.Visibility = Visibility.Collapsed;
            busy = false;
            UpdateControls();
        }
    }

    private void ShowStatus(InfoBarSeverity severity, string message)
    {
        Status.Severity = severity;
        Status.Message = message;
        Status.IsOpen = true;
    }

    private static async Task<string> CallWsl(params string[] args)
    {
        var start = new ProcessStartInfo(WslExe)
        {
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8
        };
        start.Environment["WSL_UTF8"] = "1";
        foreach (string arg in args)
            start.ArgumentList.Add(arg);
        using var process = Process.Start(start)!;
        var output = process.StandardOutput.ReadToEndAsync();
        var errors = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        string stdout = (await output).Trim();
        string stderr = (await errors).Trim();
        if (process.ExitCode != 0)
            throw new InvalidOperationException(string.IsNullOrEmpty(stderr) ? stdout : stderr);
        return stdout;
    }

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint window);
}
