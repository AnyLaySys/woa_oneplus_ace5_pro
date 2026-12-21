using System.Globalization;
using System.Numerics;
using Microsoft.UI.Xaml.Hosting;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Controls;

namespace USB.App;

public sealed partial class MainWindow : Window
{
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromSeconds(1) };
    internal static string Text(string zh, string en) =>
        CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh" ? zh : en;

    private static readonly Windows.UI.ViewManagement.UISettings Preferences = new();

    internal static void Reveal(UIElement target, float y = 12, int duration = 210)
    {
        if (!Preferences.AnimationsEnabled) return;
        var compositor = ElementCompositionPreview.GetElementVisual(target).Compositor;
        var move = compositor.CreateVector3KeyFrameAnimation();
        move.Target = nameof(UIElement.Translation);
        move.InsertKeyFrame(0, new Vector3(0, y, 0));
        move.InsertKeyFrame(1, Vector3.Zero, compositor.CreateCubicBezierEasingFunction(new(.15f, .8f), new(.25f, 1)));
        move.Duration = TimeSpan.FromMilliseconds(duration);
        target.StartAnimation(move);
        var fade = compositor.CreateScalarKeyFrameAnimation();
        fade.Target = nameof(UIElement.Opacity);
        fade.InsertKeyFrame(0, 0);
        fade.InsertKeyFrame(1, 1);
        fade.Duration = TimeSpan.FromMilliseconds(duration * .75);
        target.StartAnimation(fade);
    }

    internal static void Update(TextBlock label, string value)
    {
        if (label.Text == value) return;
        label.Text = value;
        if (label.IsLoaded) Reveal(label, 4, 140);
    }

    public MainWindow()
    {
        InitializeComponent();
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        Root.ActualThemeChanged += (_, _) => Theme();
        Theme();
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico"));
        ((OverlappedPresenter)AppWindow.Presenter).Maximize();
        Root.Loaded += (_, _) => Reveal(Dashboard, 20, 260);
        Root.SizeChanged += (_, e) =>
        {
            bool wide = e.NewSize.Width >= 720 && e.NewSize.Width > e.NewSize.Height;
            if (e.PreviousSize.Width > 0 && wide != (Dashboard.ColumnSpacing > 0))
                Reveal(Home.Visibility == Visibility.Visible ? Dashboard : GameSwitch.IsOn ? Controller : Input);
            Dashboard.ColumnDefinitions[1].Width = new GridLength(wide ? 1 : 0, GridUnitType.Star);
            Grid.SetRow(Settings, wide ? 0 : 1);
            Grid.SetColumn(Settings, wide ? 1 : 0);
            Dashboard.ColumnSpacing = wide ? 12 : 0;
            Dashboard.RowSpacing = wide ? 0 : 12;
        };
        Heading.Text = Text("键鼠控制", "Keyboard and mouse control");
        GameTitle.Text = Text("游戏手柄", "Gamepad");
        BindMode(ControlSwitch, Heading, Keys, Text("打开键盘", "Open keyboard"));
        BindMode(GameSwitch, GameTitle, OpenPad, Text("打开手柄", "Open gamepad"));
        Controller.Back += GoHome;
        Input.Back += GoHome;
        Disk.Configure(false);
        DiskTitle.Text = Text("磁盘挂载", "Disk mounting");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(DiskSwitch, DiskTitle.Text);
        Capacity.Header = Text("新建镜像大小 (GiB)", "New image size (GiB)");
        Mode.Items.Add(Text("虚拟磁盘", "Virtual disk"));
        Mode.Items.Add(Text("物理分区", "Physical partition"));
        Mode.Items.Add(Text("虚拟光驱", "Virtual optical drive"));
        Mode.Items.Add(Text("物理磁盘", "Physical disk"));
        Mode.SelectionChanged += (_, _) =>
        {
            int mode = Mode.SelectedIndex;
            SourcePath.Text = mode == 0 ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "USB.img") : "";
            PathRow.Visibility = mode == 3 ? Visibility.Collapsed : Visibility.Visible;
            Volumes.Visibility = mode == 3 ? Visibility.Visible : Visibility.Collapsed;
            SourcePath.PlaceholderText = mode == 1 ? "D:" : mode == 2 ? "ISO" : "IMG";
            Browse.Visibility = mode == 1 ? Visibility.Collapsed : Visibility.Visible;
            Capacity.Visibility = mode == 0 ? Visibility.Visible : Visibility.Collapsed;
            diskError = null;
            Reveal(MediaOptions);
        };
        Mode.SelectedIndex = 0;
        AppWindow.Closing += (_, e) => e.Cancel = disk != null;
        Files.Text = Text("文件传输", "File transfer");
        SystemSettings.Text = Text("系统 USB 设置", "System USB settings");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(Enabled, Files.Text);
        Warning.Message = Text("锁屏后仍允许连接的电脑以 SYSTEM 权限读写本地磁盘。请只连接可信电脑。", "Connected computers can read and write local drives as SYSTEM even while locked. Only connect trusted computers.");
        timer.Tick += (_, _) => Refresh();
        Activated += (_, e) => { if (e.WindowActivationState == WindowActivationState.Deactivated) Reset(); };
        Closed += (_, _) => { timer.Stop(); port?.Dispose(); };
        Refresh();
        timer.Start();
    }

    private void Theme()
    {
        bool dark = Root.ActualTheme == ElementTheme.Dark;
        var bar = AppWindow.TitleBar;
        bar.ButtonBackgroundColor = bar.ButtonInactiveBackgroundColor = Colors.Transparent;
        bar.ButtonForegroundColor = dark ? Colors.White : Colors.Black;
        bar.ButtonInactiveForegroundColor = dark ? Colors.LightGray : Colors.Gray;
    }

    private static bool Present(Guid id) =>
        CM_Get_Device_Interface_List_SizeW(out uint size, in id, 0, 0) == 0 && size > 1;

    [DllImport("cfgmgr32.dll", ExactSpelling = true)]
    private static extern uint CM_Get_Device_Interface_List_SizeW(out uint size, in Guid id, nint device, uint flags);

    private bool changing;

    private UsbLink? port;

    private void BindMode(ToggleSwitch toggle, TextBlock title, Button arrow, string hint)
    {
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(toggle, title.Text);
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(arrow, hint);
        ToolTipService.SetToolTip(arrow, hint);
        toggle.Toggled += (_, _) => Refresh();
        arrow.Click += (_, _) => OpenMode();
    }

    private void Reset()
    {
        Input.Reset();
        Controller.Reset();
    }

    private void GoHome()
    {
        if (Home.Visibility == Visibility.Visible) return;
        Reset();
        Controller.Visibility = Input.Visibility = Visibility.Collapsed;
        Home.Visibility = Visibility.Visible;
        Reveal(Home, -12);
    }

    private void OpenMode()
    {
        UIElement panel = GameSwitch.IsOn ? Controller : Input;
        Home.Visibility = Visibility.Collapsed;
        panel.Visibility = Visibility.Visible;
        Reveal(panel, 18);
    }

    private void Refresh()
    {
        bool connected = Present(new("1B0444ED-41E4-4900-8136-72AF43109A37"));
        bool game = GameSwitch.IsOn;
        if (disk?.Finished == true)
        {
            diskError = disk.Error;
            disk = null;
            DiskSwitch.IsOn = false;
        }
        bool normal = disk == null;
        DiskSwitch.IsEnabled = !connected && !game && !ControlSwitch.IsOn && (normal || DiskSwitch.IsOn);
        Mode.IsEnabled = SourcePath.IsEnabled = Browse.IsEnabled = Capacity.IsEnabled = normal;
        if (Mode.SelectedIndex == 3) Volumes.Text = disk?.Volumes ?? Text("所有带盘符的本地卷", "All local volumes with drive letters");
        MtpCard.Visibility = normal ? Visibility.Visible : Visibility.Collapsed;
        Update(DiskStatus, normal ? connected ? Text("拔线后可切换磁盘模式", "Unplug to switch modes") :
            diskError ?? Text("磁盘模式会暂停其他 USB 功能", "Disk mode pauses other USB functions") :
            !connected ? Text("请连接数据线，或关闭磁盘模式", "Connect a cable or turn off disk mode") :
            disk!.Online ? Text("已连接，请先在电脑弹出再拔线", "Connected. Eject before unplugging.") :
            Text("等待主机识别", "Waiting for host"));
        ControlSwitch.IsEnabled = normal && !game;
        GameSwitch.IsEnabled = normal && !ControlSwitch.IsOn;
        if (!connected || !(game || ControlSwitch.IsOn))
        {
            port?.Dispose();
            port = null;
        }
        else if (port == null || port.Finished) port = new UsbLink(game);
        Controller.Port = game ? port : null;
        Input.Port = game ? null : port;
        bool ready = port?.Ready == true;
        if (ready != (Keys.Visibility == Visibility.Visible || OpenPad.Visibility == Visibility.Visible))
        {
            Keys.Visibility = ready && !game ? Visibility.Visible : Visibility.Collapsed;
            OpenPad.Visibility = ready && game ? Visibility.Visible : Visibility.Collapsed;
            if (ready) OpenMode();
            else GoHome();
        }
        string message = !connected ? Text("请连接 USB 数据线", "Connect a USB cable") :
            ready ? Text("已连接", "Connected") : Text("请在电脑端开启相同功能", "Enable the same mode on your computer");
        Update(State, ControlSwitch.IsOn ? message : Text("已关闭", "Off"));
        Update(GameState, game ? message : Text("已关闭", "Off"));
        Update(Connection, connected ? Text("USB 设备模式", "USB device mode") : Text("未连接到电脑", "No PC connected"));
        changing = true;
        var state = DriverState();
        Enabled.IsOn = state == 4;
        Enabled.IsEnabled = !connected && state is 1 or 4;
        Update(Status, state switch
        {
            1 or 4 => connected ? Text("断开数据线后可切换文件传输。", "Unplug the USB cable to change file transfer.")
                : "",
            2 or 3 => Text("正在切换…", "Switching…"),
            _ => Text("无法读取 MTP 驱动状态。", "MTP driver unavailable.")
        });
        Status.Visibility = Status.Text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        if (Warning.IsOpen != Enabled.IsOn)
        {
            Warning.IsOpen = Enabled.IsOn;
            Reveal(Settings);
        }
        changing = false;
    }

    private Disk? disk;
    private string? diskError;

    private async void Pick(object sender, RoutedEventArgs e)
    {
        var picker = new Windows.Storage.Pickers.FileOpenPicker();
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
        picker.FileTypeFilter.Add(Mode.SelectedIndex == 0 ? ".img" : ".iso");
        if (await picker.PickSingleFileAsync() is { } file) SourcePath.Text = file.Path;
    }

    private async void ToggleDisk(object sender, RoutedEventArgs e)
    {
        if (!DiskSwitch.IsOn) { disk?.Dispose(); return; }
        try
        {
            int mode = Mode.SelectedIndex;
            string path = SourcePath.Text.Trim();
            string[] paths = [mode == 1 ? path.ToUpperInvariant() : path];
            if (mode is 1 or 3)
            {
                bool whole = mode == 3;
                if (whole)
                {
                    paths = DriveInfo.GetDrives().Where(d => d.DriveType is DriveType.Fixed or DriveType.Removable && d.IsReady)
                        .Select(d => d.Name[..2]).ToArray();
                    if (paths.Length is 0 or > 16) throw new IOException(Text("需要 1 至 16 个本地卷", "Requires 1 to 16 local volumes"));
                }
                else if (path.Length != 2 || !char.IsAsciiLetter(path[0]) || path[1] != ':' ||
                    new DriveInfo(path).DriveType is not (DriveType.Fixed or DriveType.Removable)) throw new ArgumentException("D:");
                var dialog = new ContentDialog
                {
                    XamlRoot = Root.XamlRoot,
                    Title = (whole ? Text("导出磁盘 ", "Export disk ") : Text("导出分区 ", "Export volume ")) + string.Join("  ", paths),
                    Content = whole ? Text("系统卷和占用中的卷只读。其他卷由电脑独占，可写入或格式化。", "System and busy volumes are read-only. The computer can write to or format exclusively locked volumes.") : Text("电脑可以覆盖或格式化整个分区。请先备份数据。", "The computer can overwrite or format this volume. Back up your data first."),
                    PrimaryButtonText = whole ? Text("全部导出", "Export all") : Text("独占导出", "Export exclusively"),
                    CloseButtonText = Text("取消", "Cancel")
                };
                if (await dialog.ShowAsync() != ContentDialogResult.Primary || !DiskSwitch.IsEnabled)
                {
                    DiskSwitch.IsOn = false;
                    return;
                }
            }
            else if (!Path.IsPathFullyQualified(path) || path[1] != ':' ||
                !path.EndsWith(mode == 0 ? ".img" : ".iso", StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException(Text("请填写完整镜像路径", "Enter a full image path"));
            long size = mode == 0 && !File.Exists(path) ? checked((long)Capacity.Value) << 30 : 0;
            disk = new Disk(paths, mode, size);
            Refresh();
        }
        catch (Exception ex)
        {
            DiskSwitch.IsOn = false;
            diskError = ex.Message;
            Refresh();
        }
    }

    private async void Toggle(object sender, RoutedEventArgs e)
    {
        if (changing || !Enabled.IsEnabled) return;
        timer.Stop();
        Status.Visibility = Visibility.Visible;
        Update(Status, Text("正在切换…", "Switching…"));
        Enabled.IsEnabled = false;
        try
        {
            using var process = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(
                Path.Combine(Environment.SystemDirectory, "sc.exe"), (Enabled.IsOn ? "start" : "stop") + " qcom_mtp")
                { CreateNoWindow = true });
            if (process != null) await process.WaitForExitAsync();
        }
        catch (System.ComponentModel.Win32Exception) { }
        Refresh();
        timer.Start();
    }

    private async void OpenSettings(object sender, RoutedEventArgs e) =>
        await Windows.System.Launcher.LaunchUriAsync(new Uri("ms-settings:usb"));

    private static unsafe uint DriverState()
    {
        nint manager = OpenSCManagerW(0, 0, 1);
        if (manager == 0) return 0;
        nint service = OpenServiceW(manager, "qcom_mtp", 4);
        CloseServiceHandle(manager);
        if (service == 0) return 0;
        uint* data = stackalloc uint[7];
        uint state = QueryServiceStatus(service, data) != 0 ? data[1] : 0;
        CloseServiceHandle(service);
        return state;
    }

    [DllImport("advapi32.dll", ExactSpelling = true)]
    private static extern nint OpenSCManagerW(nint machine, nint database, uint access);

    [DllImport("advapi32.dll", ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern nint OpenServiceW(nint manager, string name, uint access);

    [DllImport("advapi32.dll")]
    private static extern unsafe int QueryServiceStatus(nint service, uint* state);

    [DllImport("advapi32.dll")]
    private static extern int CloseServiceHandle(nint handle);
}
