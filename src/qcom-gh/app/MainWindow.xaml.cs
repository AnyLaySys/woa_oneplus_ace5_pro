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

public sealed partial class MainWindow : Window
{
    private const string Registrations = @"Software\Microsoft\Windows\CurrentVersion\Lxss";
    private static readonly string WslExe = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "WSL", "wsl.exe");
    private static readonly string Gunyah = Path.Combine(Path.GetDirectoryName(WslExe)!, "Gunyah");
    private static readonly string InstallRoot = Path.Combine(Gunyah, "Distros");
    private readonly bool chinese = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    private string? imagePath;
    private bool busy;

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
        int width = Math.Min((int)(480 * scale), area.Width);
        int height = Math.Min((int)(560 * scale), area.Height);
        AppWindow.MoveAndResize(new RectInt32(area.X + (area.Width - width) / 2, area.Y + (area.Height - height) / 2, width, height));

        DistroTitle.Text = Text("WSL 2 发行版", "WSL 2 distributions");
        AutomationProperties.SetName(Distros, DistroTitle.Text);
        Distros.PlaceholderText = Text("尚无已安装的发行版", "No distributions installed");
        StartLabel.Text = Text("启动", "Launch");
        StopButton.Content = Text("关闭 WSL", "Shut down WSL");
        InstallTitle.Text = Text("安装发行版", "Install a distribution");
        BrowseLabel.Text = Text("选择 .wsl 文件", "Choose .wsl file");
        DistroName.Header = Text("发行版名称", "Distribution name");
        InstallButton.Content = Text("安装", "Install");
        RefreshDistros();
        Activated += (_, args) =>
        {
            if (!busy && args.WindowActivationState != WindowActivationState.Deactivated)
                RefreshDistros();
        };
    }

    private string Text(string zh, string en) => chinese ? zh : en;

    private void RefreshDistros(string? selected = null)
    {
        selected ??= Distros.SelectedItem as string;
        var names = ReadDistros(true);
        Distros.ItemsSource = names;
        Distros.SelectedIndex = Math.Max(0, Array.IndexOf(names, selected));
        UpdateControls();
    }

    private static string[] ReadDistros(bool gunyahOnly)
    {
        var names = new List<string>();
        using var registrations = Registry.CurrentUser.OpenSubKey(Registrations);
        if (registrations is null)
            return [];

        foreach (string key in registrations.GetSubKeyNames())
        {
            using var distro = registrations.OpenSubKey(key);
            if (distro?.GetValue("DistributionName") is not string name)
                continue;
            if (gunyahOnly)
            {
                if (distro.GetValue("Version") is not 2 || distro.GetValue("BasePath") is not string path ||
                    !string.Equals(distro.GetValue("VhdFileName", "ext4.vhdx") as string, "ext4.vhdx", StringComparison.OrdinalIgnoreCase))
                    continue;
                if (path.StartsWith(@"\\?\", StringComparison.Ordinal))
                    path = path[4..];
                if (!path.Equals(Gunyah, StringComparison.OrdinalIgnoreCase) &&
                    !path.Equals(Path.Combine(Gunyah, "Distro"), StringComparison.OrdinalIgnoreCase) &&
                    !(string.Equals(Path.GetDirectoryName(path), InstallRoot, StringComparison.OrdinalIgnoreCase) &&
                      Guid.TryParseExact(Path.GetFileName(path), "N", out _)))
                    continue;
            }
            names.Add(name);
        }

        return names.Order(StringComparer.CurrentCultureIgnoreCase).ToArray();
    }

    private void UpdateControls()
    {
        Distros.IsEnabled = !busy && Distros.Items.Count > 0;
        StartButton.IsEnabled = !busy && Distros.SelectedItem is string;
        StopButton.IsEnabled = !busy && File.Exists(WslExe);
        BrowseButton.IsEnabled = !busy;
        DistroName.IsEnabled = !busy && imagePath is not null;
        InstallButton.IsEnabled = DistroName.IsEnabled && !string.IsNullOrWhiteSpace(DistroName.Text);
    }

    private void SelectionChanged(object sender, SelectionChangedEventArgs args) => UpdateControls();

    private void NameChanged(object sender, TextChangedEventArgs args) => UpdateControls();

    private async void ChooseImage(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        var picker = new FileOpenPicker(AppWindow.Id);
        picker.FileTypeFilter.Add(".wsl");
        var file = await picker.PickSingleFileAsync();
        if (file is null)
            return;

        imagePath = file.Path;
        ImageLabel.Text = Path.GetFileName(imagePath);
        ImageLabel.Visibility = Visibility.Visible;
        DistroName.Text = Path.GetFileNameWithoutExtension(imagePath);
    }, showProgress: false);

    private async void InstallImage(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        string name = DistroName.Text.Trim();
        if (ReadDistros(false).Contains(name, StringComparer.OrdinalIgnoreCase))
            throw new InvalidOperationException(Text("已有同名发行版，请换一个名称。", "A distribution with this name already exists. Choose a different name."));

        if (!await PrepareVm())
            return;

        string location = Path.Combine(InstallRoot, Guid.NewGuid().ToString("N"));
        await CallWsl("--install", "--from-file", imagePath!, "--name", name, "--location", location, "--no-launch");
        RefreshDistros(name);
        if (!string.Equals(Distros.SelectedItem as string, name, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException(Text("WSL 未登记新的发行版。", "WSL did not register the new distribution."));

        imagePath = null;
        ImageLabel.Visibility = Visibility.Collapsed;
        DistroName.Text = "";
        ShowStatus(InfoBarSeverity.Success, Text($"已安装 {name}。", $"{name} installed."));
    });

    private async void StartDistro(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        if (Distros.SelectedItem is not string name || !await PrepareVm(name))
            return;

        var start = new ProcessStartInfo(WslExe) { UseShellExecute = true };
        foreach (string arg in new[] { "--distribution", name, "--cd", "/" })
            start.ArgumentList.Add(arg);
        using var terminal = Process.Start(start);
    });

    private async void StopWsl(object sender, RoutedEventArgs args) => await Run(async () =>
    {
        if (!await PrepareVm())
            return;
        ShowStatus(InfoBarSeverity.Success, Text("WSL 已关闭。", "WSL shut down."));
    });

    private async Task<bool> PrepareVm(string? starting = null)
    {
        string[] running = await GetRunningDistros();
        if (starting is not null && running.Contains(starting, StringComparer.OrdinalIgnoreCase))
            return true;

        if (running.Length > 0)
        {
            var dialog = new ContentDialog
            {
                XamlRoot = ((FrameworkElement)Content).XamlRoot,
                Title = Text("关闭正在运行的 WSL？", "Shut down running WSL distributions?"),
                Content = string.Join(", ", running),
                PrimaryButtonText = Text("关闭并继续", "Shut down and continue"),
                CloseButtonText = Text("取消", "Cancel"),
                DefaultButton = ContentDialogButton.Close
            };
            if (await dialog.ShowAsync() != ContentDialogResult.Primary)
                return false;
        }
        await CallWsl("--shutdown");
        return true;
    }

    private static async Task<string[]> GetRunningDistros()
    {
        var names = ReadDistros(false);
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
