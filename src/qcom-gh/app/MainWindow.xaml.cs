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
    private int memoryGiB;
    private bool busy;
    private readonly CancellationTokenSource windowLifetime = new();
    private bool wslgRunning;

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

        DistroTitle.Text = Text("WSL 2 发行版", "WSL 2 distributions");
        AutomationProperties.SetName(Distros, DistroTitle.Text);
        EmptyDistros.Text = Text("尚无已安装的发行版", "No distributions installed");
        ImportLabel.Text = Text("导入 .wsl", "Import .wsl");
        StartLabel.Text = Text("启动", "Launch");
        DeleteLabel.Text = Text("删除", "Delete");
        StopButton.Content = Text("关闭 WSL", "Shut down WSL");
        MemoryTitle.Text = Text("虚拟机内存", "Virtual machine memory");
        MemoryHint.Text = Text("适用于所有 Gunyah 发行版。关闭 WSL 后，下次启动时生效。",
            "Applies to all Gunyah distributions after shutting down and starting WSL again.");
        AutomationProperties.SetName(Memory, MemoryTitle.Text);
        SaveMemoryButton.Content = Text("保存", "Save");
        memoryGiB = Registry.GetValue(MemoryKey, "MemoryGiB", 4) is int size && size is >= 1 and <= 4 ? size : 4;
        Memory.ItemsSource = new[] { "1 GiB", "2 GiB", "3 GiB", "4 GiB" };
        Memory.SelectedIndex = memoryGiB - 1;
        RefreshDistros();
        Closed += (_, _) => windowLifetime.Cancel();
        Activated += (_, args) =>
        {
            if (!busy && args.WindowActivationState != WindowActivationState.Deactivated)
                RefreshDistros();
        };
    }

    private string Text(string zh, string en) => chinese ? zh : en;

    private void RefreshDistros(string? selected = null)
    {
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
        Distros.IsEnabled = !busy;
        StartButton.IsEnabled = DeleteButton.IsEnabled = !busy && Distros.SelectedItem is Distro;
        WslgButton.IsEnabled = !busy && !wslgRunning && Distros.SelectedItem is Distro;
        StopButton.IsEnabled = !busy && File.Exists(WslExe);
        ImportButton.IsEnabled = !busy;
        Memory.IsEnabled = !busy;
        SaveMemoryButton.IsEnabled = !busy && Memory.SelectedIndex >= 0 && Memory.SelectedIndex + 1 != memoryGiB;
    }

    private void SelectionChanged(object sender, SelectionChangedEventArgs args) => UpdateControls();

    private async void SaveMemory(object sender, RoutedEventArgs args) => await Run(() =>
    {
        int size = Memory.SelectedIndex + 1;
        string dtb = size == 4 ? "guest.dtb" : $"guest-{size}g.dtb";
        if (!File.Exists(Path.Combine(Gunyah, dtb)))
            throw new InvalidOperationException(Text("缺少对应内存的虚拟机配置。", "The VM configuration for this memory size is missing."));

        Registry.SetValue(MemoryKey, "MemoryGiB", size, RegistryValueKind.DWord);
        memoryGiB = size;
        ShowStatus(InfoBarSeverity.Success, Text($"已保存 {size} GiB。重新启动 WSL 后生效。",
            $"{size} GiB saved. Takes effect after restarting WSL."));
        return Task.CompletedTask;
    }, showProgress: false);

    private async void ImportDistro(object sender, RoutedEventArgs args) => await Run(async () =>
    {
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

    private async Task<bool> PrepareVm(string? starting = null)
    {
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
        if (busy)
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
            ShowStatus(InfoBarSeverity.Error, error.Message);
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
