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
    private static readonly int[] DiskModes = [3, 1, 0, 2];
    private int SelectedMode => DiskModes[Mode.SelectedIndex];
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
        if (AppWindow.Presenter is OverlappedPresenter presenter) presenter.Maximize();
        Root.Loaded += (_, _) =>
        {
            Refresh();
            timer.Start();
            Reveal(Dashboard, 20, 260);
        };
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
        CameraTitle.Text = Text("相机共享", "Camera sharing");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(CameraSwitch, CameraTitle.Text);
        Lens.Items.Add(Text("前置", "Front") + " · IMX471");
        Lens.Items.Add(Text("主摄", "Main") + " · IMX906");
        Lens.Items.Add(Text("超广角", "Ultrawide") + " · IMX355");
        Lens.Items.Add(Text("微距", "Macro") + " · OV02B10");
        Lens.SelectedIndex = 0;
        Lens.SelectionChanged += (_, _) => lens = Lens.SelectedIndex;
        CameraSwitch.Toggled += TogglePort;
        MicTitle.Text = Text("音频输入", "Audio input");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(MicSwitch, MicTitle.Text);
        MicSwitch.Toggled += TogglePort;
        SpeakerTitle.Text = Text("音频输出", "Audio output");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(SpeakerSwitch, SpeakerTitle.Text);
        SpeakerSwitch.Toggled += TogglePort;
        DisplayTitle.Text = Text("扩展显示", "Extend display");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(DisplaySwitch, DisplayTitle.Text);
        DisplaySwitch.Toggled += TogglePort;
        Screen.SizeChanged += (_, e) =>
        {
            double w = e.NewSize.Width, h = e.NewSize.Height;
            Picture.Width = Math.Max(w, h);
            Picture.Height = Math.Min(w, h);
            Rotation.Angle = h > w ? 90 : 0;
        };
        SerialTitle.Text = Text("串口终端", "Serial terminal");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(SerialSwitch, SerialTitle.Text);
        NetTitle.Text = Text("网络共享", "USB tethering");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(NetSwitch, NetTitle.Text);
        SerialSwitch.Toggled += TogglePort;
        NetSwitch.Toggled += TogglePort;
        GameTitle.Text = Text("游戏手柄", "Gamepad");
        BindMode(ControlSwitch, Heading, Keys, Text("打开键盘", "Open keyboard"));
        BindMode(GameSwitch, GameTitle, OpenPad, Text("打开手柄", "Open gamepad"));
        Controller.Back += GoHome;
        Input.Back += GoHome;
        DiskTitle.Text = Text("磁盘导出", "Disk export");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(DiskSwitch, DiskTitle.Text);
        Capacity.Header = Text("新建镜像大小 (GiB)", "New image size (GiB)");
        Mode.Items.Add(Text("物理磁盘", "Physical disk"));
        Mode.Items.Add(Text("物理分区", "Physical partition"));
        Mode.Items.Add(Text("虚拟磁盘", "Virtual disk"));
        Mode.Items.Add(Text("虚拟光驱", "Virtual optical drive"));
        Mode.SelectionChanged += (_, _) =>
        {
            int mode = SelectedMode;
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
        Files.Text = Text("文件传输", "File transfer");
        SystemSettings.Text = Text("系统 USB 设置", "System USB settings");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(Enabled, Files.Text);
        Warning.Message = Text("锁屏后仍允许连接的电脑以 SYSTEM 权限读写本地磁盘。请只连接可信电脑。", "Connected computers can read and write local drives as SYSTEM even while locked. Only connect trusted computers.");
        timer.Tick += (_, _) => Refresh();
        Activated += (_, e) => { if (e.WindowActivationState == WindowActivationState.Deactivated) Reset(); };
        Closed += (_, _) => { timer.Stop(); stream?.Cancel(); driver.Dispose(); };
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

    private readonly UsbDriver driver = new();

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

    private CancellationTokenSource? stream;
    private string? portError;

    [DllImport("UsbDevice.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern bool StartSharing(string inf);

    private async void TogglePort(object sender, RoutedEventArgs e)
    {
        if (changing) return;
        portError = null;
        int previous = audio;
        audio = (SpeakerSwitch.IsOn ? 1 : 0) | (MicSwitch.IsOn ? 2 : 0);
        if (previous != 0 && audio != 0) { Refresh(); return; }
        stream?.Cancel();
        try
        {
            bool display = DisplaySwitch.IsOn;
            bool camera = CameraSwitch.IsOn;
            driver.Input(display || camera || audio != 0 ? 16 : NetSwitch.IsOn ? 15 : SerialSwitch.IsOn ? 12 : 3);
            Refresh();
            if (NetSwitch.IsOn)
            {
                if (!await Task.Run(() => StartSharing(Path.Combine(AppContext.BaseDirectory, "OemVista.inf"))) && NetSwitch.IsOn)
                {
                    portError = Text("网络共享失败，请检查设备的上网连接", "Sharing failed. Check the device’s Internet connection.");
                    Refresh();
                }
                return;
            }
            if (!display && !camera && audio == 0 && !SerialSwitch.IsOn) return;
            using var source = new CancellationTokenSource();
            stream = source;
            try
            {
                if (audio != 0) await Task.Run(() => ShareAudio(source.Token));
                else if (display) await ShowDisplay(source.Token);
                else if (camera) await ShareCamera(source.Token);
                else await Task.Run(() => driver.Terminal(source.Token));
            }
            catch (Exception) when (source.IsCancellationRequested) { }
            finally { if (stream == source) stream = null; }
        }
        catch (Exception ex)
        {
            if (audio != 0) MicSwitch.IsOn = SpeakerSwitch.IsOn = false;
            else ((ToggleSwitch)sender).IsOn = false;
            portError = ex.Message;
            Refresh();
        }
    }

    private void Refresh()
    {
        bool connected = Present(new("1B0444ED-41E4-4900-8136-72AF43109A37"));
        bool game = GameSwitch.IsOn;
        (int mode, int flags, string path) state;
        try { state = driver.State(); }
        catch (System.ComponentModel.Win32Exception ex)
        {
            MicSwitch.IsEnabled = SpeakerSwitch.IsEnabled = CameraSwitch.IsEnabled = DisplaySwitch.IsEnabled = NetSwitch.IsEnabled = SerialSwitch.IsEnabled = ControlSwitch.IsEnabled = GameSwitch.IsEnabled = DiskSwitch.IsEnabled = Enabled.IsEnabled = false;
            Update(Connection, ex.Message);
            return;
        }
        bool serial = (state.flags & 0x40000) != 0;
        bool net = (state.flags & 0x80000) != 0;
        bool display = DisplaySwitch.IsOn;
        bool camera = CameraSwitch.IsOn;
        bool normal = audio == 0 && !camera && state.mode < 0 && !serial && !net && !display;
        bool online = (state.flags & 0x20000) != 0;
        changing = true;
        if (state.mode >= 0)
        {
            Mode.SelectedIndex = Array.IndexOf(DiskModes, state.mode);
            if (state.mode != 3) SourcePath.Text = state.path;
        }
        if (!pending) DiskSwitch.IsOn = state.mode >= 0;
        bool idle = !connected && !game && !ControlSwitch.IsOn;
        DiskSwitch.IsEnabled = audio == 0 && !camera && !display && !serial && !net && idle;
        Mode.IsEnabled = SourcePath.IsEnabled = Browse.IsEnabled = Capacity.IsEnabled = normal;
        if (SelectedMode == 3) Volumes.Text = normal ? Text("所有带盘符的本地卷", "All local volumes with drive letters")
            : string.Join("   ", state.path.Select((letter, i) => letter + ((state.flags & (1 << i)) != 0 ? ": RO" : ": RW")));
        MtpCard.Visibility = normal ? Visibility.Visible : Visibility.Collapsed;
        Update(DiskStatus, diskError ?? (audio != 0 ? Text("音频共享已开启", "Audio sharing is on") : camera ? Text("相机共享已开启", "Camera sharing is on") : display ? Text("扩展显示已开启", "Extended display is on") : net ? Text("网络共享已开启", "USB tethering is on") : serial ? Text("串口终端已开启", "Serial terminal is on") : normal ? connected ? Text("拔线后可切换磁盘模式", "Unplug to switch modes") :
            Text("磁盘模式会暂停其他 USB 功能", "Disk mode pauses other USB functions") :
            !connected ? Text("请连接数据线，或关闭磁盘模式", "Connect a cable or turn off disk mode") :
            online ? Text("已连接，请先在电脑弹出再拔线", "Connected. Eject before unplugging.") :
            Text("等待主机识别", "Waiting for host")));
        ControlSwitch.IsEnabled = normal && !game;
        GameSwitch.IsEnabled = normal && !ControlSwitch.IsOn;
        bool active = connected && (game || ControlSwitch.IsOn);
        bool video = normal && !game && !ControlSwitch.IsOn;
        MicSwitch.IsEnabled = SpeakerSwitch.IsEnabled = audio != 0 || video;
        DisplaySwitch.IsEnabled = display || video;
        CameraSwitch.IsEnabled = camera || video;
        SerialSwitch.IsEnabled = serial || normal && idle;
        NetSwitch.IsEnabled = net || normal && idle;
        string off = connected ? Text("拔线后可开启", "Unplug to enable") : Text("已关闭", "Off");
        Update(SerialState, serial ? online ? Text("终端已连接", "Terminal connected") :
            Text("等待 USB Host", "Waiting for USB Host") : off);
        Update(NetState, net ? online ? Text("已连接", "Connected") : Text("等待主机识别", "Waiting for host") : off);
        if (normal) driver.Input(active ? game ? 5 : 4 : 3);
        Controller.Port = active && game ? driver : null;
        Input.Port = active && !game ? driver : null;
        bool ready = active && online;
        if (ready != (Keys.Visibility == Visibility.Visible || OpenPad.Visibility == Visibility.Visible))
        {
            Keys.Visibility = ready && !game ? Visibility.Visible : Visibility.Collapsed;
            OpenPad.Visibility = ready && game ? Visibility.Visible : Visibility.Collapsed;
            if (ready) OpenMode();
            else GoHome();
        }
        string message = !connected ? Text("请连接 USB 数据线", "Connect a USB cable") :
            ready ? Text("已连接", "Connected") : Text("请在电脑端开启相同功能", "Enable the same mode on your computer");
        string waiting = !connected ? message : Text("等待应用调用", "Waiting for audio use");
        Update(MicState, !MicSwitch.IsOn ? Text("已关闭", "Off") : (audioLive & 2) != 0 ? Text("录音中", "Recording") : waiting);
        Update(SpeakerState, !SpeakerSwitch.IsOn ? Text("已关闭", "Off") : (audioLive & 1) != 0 ? Text("播放中", "Playing") : waiting);
        Update(CameraState, camera ? !connected ? message : cameraLive ? Text("采集中", "Streaming") : Text("等待应用调用", "Waiting for camera use") : Text("已关闭", "Off"));
        Update(DisplayState, Screen.Visibility == Visibility.Visible ? Text("已连接", "Connected") : display ? message : Text("已关闭", "Off"));
        Update(State, ControlSwitch.IsOn ? message : Text("已关闭", "Off"));
        Update(GameState, game ? message : Text("已关闭", "Off"));
        Update(Connection, portError ?? (connected ? Text("USB 设备模式", "USB device mode") : Text("未连接到电脑", "No PC connected")));
        Enabled.IsOn = (state.flags & 0x10000) != 0;
        Enabled.IsEnabled = !connected;
        Update(Status, connected ? Text("断开数据线后可切换文件传输。", "Unplug the USB cable to change file transfer.") : "");
        Status.Visibility = Status.Text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        if (Warning.IsOpen != Enabled.IsOn)
        {
            Warning.IsOpen = Enabled.IsOn;
            Reveal(Settings);
        }
        changing = false;
    }

    private string? diskError;
    private bool pending;

    private async void Pick(object sender, RoutedEventArgs e)
    {
        var picker = new Windows.Storage.Pickers.FileOpenPicker();
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
        picker.FileTypeFilter.Add(SelectedMode == 0 ? ".img" : ".iso");
        if (await picker.PickSingleFileAsync() is { } file) SourcePath.Text = file.Path;
    }

    private async void ToggleDisk(object sender, RoutedEventArgs e)
    {
        if (changing || pending) return;
        pending = true;
        diskError = null;
        try
        {
            if (!DiskSwitch.IsOn) { driver.Select(6); return; }
            int mode = SelectedMode;
            string path = SourcePath.Text.Trim();
            if (path.Length > 0) path = char.ToUpperInvariant(path[0]) + path[1..];
            if (mode is 1 or 3)
            {
                bool whole = mode == 3;
                string title = path;
                if (whole)
                {
                    var paths = DriveInfo.GetDrives().Where(d => d.DriveType is DriveType.Fixed or DriveType.Removable && d.IsReady)
                        .Select(d => d.Name[..2]).ToArray();
                    if (paths.Length is 0 or > 16) throw new IOException(Text("需要 1 至 16 个本地卷", "Requires 1 to 16 local volumes"));
                    title = string.Join("  ", paths);
                    path = string.Concat(paths.Select(p => p[0]));
                }
                else if (path.Length != 2 || !char.IsAsciiLetter(path[0]) || path[1] != ':' ||
                    new DriveInfo(path).DriveType is not (DriveType.Fixed or DriveType.Removable)) throw new ArgumentException("D:");
                var dialog = new ContentDialog
                {
                    XamlRoot = Root.XamlRoot,
                    Title = (whole ? Text("导出磁盘 ", "Export disk ") : Text("导出分区 ", "Export volume ")) + title,
                    Content = whole ? Text("系统卷和占用中的卷只读。其他卷由电脑独占，可写入或格式化。", "System and busy volumes are read-only. The computer can write to or format exclusively locked volumes.") : Text("电脑可以覆盖或格式化整个分区。请先备份数据。", "The computer can overwrite or format this volume. Back up your data first."),
                    PrimaryButtonText = whole ? Text("全部导出", "Export all") : Text("独占导出", "Export exclusively"),
                    CloseButtonText = Text("取消", "Cancel")
                };
                if (await dialog.ShowAsync() != ContentDialogResult.Primary || !DiskSwitch.IsEnabled) return;
            }
            else if (!Path.IsPathFullyQualified(path) || path[1] != ':' ||
                !path.EndsWith(mode == 0 ? ".img" : ".iso", StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException(Text("请填写完整镜像路径", "Enter a full image path"));
            int size = mode == 0 && !File.Exists(path) ? checked((int)Capacity.Value) : 0;
            driver.Mount(mode, size, path);
        }
        catch (Exception ex) { diskError = ex.Message; }
        finally
        {
            pending = false;
            Refresh();
        }
    }

    private void Toggle(object sender, RoutedEventArgs e)
    {
        if (changing || !Enabled.IsEnabled) return;
        try { driver.Select(Enabled.IsOn ? 2 : 1); }
        catch (System.ComponentModel.Win32Exception ex) { diskError = ex.Message; }
        Refresh();
    }

    private async void OpenSettings(object sender, RoutedEventArgs e) =>
        await Windows.System.Launcher.LaunchUriAsync(new Uri("ms-settings:usb"));
}
