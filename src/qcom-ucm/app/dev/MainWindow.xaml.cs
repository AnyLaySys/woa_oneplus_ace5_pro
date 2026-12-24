using Microsoft.UI.Xaml.Automation;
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
        DeviceModel.Text = Microsoft.Win32.Registry.GetValue(@"HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Control\USBFN", "ProductString", null) as string ?? "USB";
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
            ArrangeDisplay();
        };
        Heading.Text = Text("键鼠控制", "Keyboard and mouse control");
        BindPort(CameraSwitch, CameraTitle, Text("相机共享", "Camera sharing"));
        Lens.Items.Add(Text("前置", "Front") + " · IMX471");
        Lens.Items.Add(Text("主摄", "Main") + " · IMX906");
        Lens.Items.Add(Text("超广角", "Ultrawide") + " · IMX355");
        Lens.Items.Add(Text("微距", "Macro") + " · OV02B10");
        Lens.SelectedIndex = 0;
        Lens.SelectionChanged += (_, _) => lens = Lens.SelectedIndex;
        BindPort(MicSwitch, MicTitle, Text("音频输入", "Audio input"));
        BindPort(SpeakerSwitch, SpeakerTitle, Text("音频输出", "Audio output"));
        BindPort(MirrorSwitch, MirrorTitle, Text("屏幕镜像", "Screen mirroring"));
        int[] rates = [120, 90, 72, 60];
        foreach (int rate in rates) MirrorMode.Items.Add($"{rate} FPS");
        MirrorMode.SelectionChanged += (_, _) => mirrorRate = rates[MirrorMode.SelectedIndex];
        MirrorMode.SelectedIndex = 0;
        BindPort(DisplaySwitch, DisplayTitle, Text("扩展显示", "Extend display"));
        Screen.SizeChanged += (_, e) =>
        {
            double w = e.NewSize.Width, h = e.NewSize.Height;
            Picture.Width = Math.Max(w, h);
            Picture.Height = Math.Min(w, h);
            Rotation.Angle = h > w ? 90 : 0;
        };
        BindPort(SerialSwitch, SerialTitle, Text("串口终端", "Serial terminal"));
        BindPort(NetSwitch, NetTitle, Text("网络共享", "USB tethering"));
        GameTitle.Text = Text("游戏手柄", "Gamepad");
        BindMode(ControlSwitch, Heading, Keys, Text("打开键盘", "Open keyboard"));
        BindMode(GameSwitch, GameTitle, OpenPad, Text("打开手柄", "Open gamepad"));
        Controller.Back += GoHome;
        Input.Back += GoHome;
        DiskTitle.Text = Text("磁盘导出", "Disk export");
        AutomationProperties.SetName(DiskSwitch, DiskTitle.Text);
        Capacity.Header = Text("新建镜像大小 (GiB)", "New image size (GiB)");
        Mode.Items.Add(Text("本地卷", "Local volumes"));
        Mode.Items.Add(Text("虚拟盘", "Virtual drive"));
        SourcePath.Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "USB.img");
        SourcePath.TextChanged += (_, _) => UpdateCapacity();
        Mode.SelectionChanged += (_, _) =>
        {
            PathRow.Visibility = Mode.SelectedIndex == 1 ? Visibility.Visible : Visibility.Collapsed;
            UpdateCapacity();
            diskError = null;
            Reveal(MediaOptions);
        };
        Mode.SelectedIndex = 0;
        Files.Text = Text("文件传输", "File transfer");
        SystemSettings.Text = Text("系统 USB 设置", "System USB settings");
        AutomationProperties.SetName(Enabled, Files.Text);
        Warning.Message = Text("锁屏后电脑仍可读写本地文件，请仅连接可信电脑。", "Connected computers can read and write local drives as SYSTEM even while locked. Only connect trusted computers.");
        timer.Tick += (_, _) => Refresh();
        Activated += (_, e) => { if (e.WindowActivationState == WindowActivationState.Deactivated) Reset(); };
        Closed += (_, _) =>
        {
            timer.Stop();
            foreach (var stream in streams.Values) stream.Stop.Cancel();
            driver.Dispose();
            ShareNetwork(null);
            sharing.GetAwaiter().GetResult();
        };
    }

    private void Theme()
    {
        bool dark = Root.ActualTheme == ElementTheme.Dark;
        var bar = AppWindow.TitleBar;
        bar.ButtonBackgroundColor = bar.ButtonInactiveBackgroundColor = Colors.Transparent;
        bar.ButtonForegroundColor = dark ? Colors.White : Colors.Black;
        bar.ButtonInactiveForegroundColor = dark ? Colors.LightGray : Colors.Gray;
    }

    private bool changing;

    private readonly UsbDriver driver = new();

    private void BindPort(ToggleSwitch toggle, TextBlock title, string name)
    {
        title.Text = name;
        AutomationProperties.SetName(toggle, name);
        toggle.Toggled += TogglePort;
    }

    private void BindMode(ToggleSwitch toggle, TextBlock title, Button arrow, string hint)
    {
        AutomationProperties.SetName(toggle, title.Text);
        AutomationProperties.SetName(arrow, hint);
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
        ArrangeDisplay();
        Reveal(Home, -12);
    }

    private void OpenMode()
    {
        UIElement panel = GameSwitch.IsOn ? Controller : Input;
        Home.Visibility = Visibility.Collapsed;
        panel.Visibility = Visibility.Visible;
        ArrangeDisplay();
        Reveal(panel, 18);
    }

    private readonly Dictionary<int, (CancellationTokenSource Stop, Task Work)> streams = new();
    private string? portError;

    [DllImport("UsbDevice.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern bool SetSharing(string? inf, bool online);

    private Task<bool> sharing = Task.FromResult(true);

    private bool? network;

    private void ShareNetwork(bool? online)
    {
        if (network == online) return;
        network = online;
        sharing = sharing.ContinueWith(_ => SetSharing(online.HasValue ? Path.Combine(AppContext.BaseDirectory, "OemVista.inf") : null, online == true), TaskScheduler.Default);
    }

    private async void TogglePort(object sender, RoutedEventArgs e)
    {
        if (changing) return;
        portError = null;
        var toggle = (ToggleSwitch)sender;
        int channel = toggle == NetSwitch ? UsbDriver.Network : toggle == SerialSwitch ? UsbDriver.Serial :
            toggle == CameraSwitch ? UsbDriver.Camera : toggle == MicSwitch || toggle == SpeakerSwitch ? UsbDriver.Audio : UsbDriver.Screen;
        bool on = toggle.IsOn;
        if (channel == UsbDriver.Audio)
        {
            int previous = audio;
            audio = (SpeakerSwitch.IsOn ? 1 : 0) | (MicSwitch.IsOn ? 2 : 0);
            if (previous != 0 && audio != 0) { Refresh(); return; }
        }
        try
        {
            int mode = !on ? 3 : toggle == NetSwitch ? 15 : toggle == SerialSwitch ? 12 : toggle == DisplaySwitch ? 17 : 16;
            driver.Select(channel | mode);
            if (streams.TryGetValue(channel, out var prior)) prior.Stop.Cancel();
            Refresh();
            if (!on || toggle == NetSwitch) return;
            using var source = new CancellationTokenSource();
            var work = RunStream(toggle, prior.Work, source.Token);
            streams[channel] = (source, work);
            try { await work; }
            catch (Exception) when (source.IsCancellationRequested) { }
            finally
            {
                if (streams[channel].Stop == source) streams.Remove(channel);
            }
        }
        catch (Exception ex)
        {
            if (channel == UsbDriver.Audio) MicSwitch.IsOn = SpeakerSwitch.IsOn = false;
            else if (!on)
            {
                changing = true;
                toggle.IsOn = true;
                changing = false;
            }
            else toggle.IsOn = false;
            portError = ex.Message;
            Refresh();
        }
    }

    private async Task RunStream(ToggleSwitch toggle, Task? prior, CancellationToken stop)
    {
        if (prior != null) await prior.ConfigureAwait(ConfigureAwaitOptions.SuppressThrowing | ConfigureAwaitOptions.ContinueOnCapturedContext);
        if (stop.IsCancellationRequested) return;
        if (toggle == CameraSwitch) await ShareCamera(stop);
        else if (toggle == DisplaySwitch) await ShowDisplay(stop);
        else if (toggle == MirrorSwitch) await Task.Run(() => ShareMirror(stop));
        else if (toggle == SerialSwitch) await Task.Run(() => driver.Terminal(stop));
        else await Task.Run(() => ShareAudio(stop));
    }

    private static void Caption(TextBlock label, string text)
    {
        Update(label, text);
        label.Visibility = text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
    }

    private void Refresh()
    {
        bool game = GameSwitch.IsOn;
        (int mode, int flags, string path) state;
        try { state = driver.State(); }
        catch (System.ComponentModel.Win32Exception ex)
        {
            MicSwitch.IsEnabled = SpeakerSwitch.IsEnabled = CameraSwitch.IsEnabled = MirrorSwitch.IsEnabled = DisplaySwitch.IsEnabled = NetSwitch.IsEnabled = SerialSwitch.IsEnabled = ControlSwitch.IsEnabled = GameSwitch.IsEnabled = DiskSwitch.IsEnabled = Enabled.IsEnabled = false;
            Update(Connection, ex.Message);
            return;
        }
        bool connected = (state.flags & 0x200000) != 0;
        bool serial = SerialSwitch.IsOn;
        bool net = NetSwitch.IsOn;
        ShareNetwork(net ? (state.flags & 0x80000) != 0 : null);
        bool mirror = MirrorSwitch.IsOn;
        bool display = DisplaySwitch.IsOn;
        bool camera = CameraSwitch.IsOn;
        bool disk = state.mode >= 0;
        bool keyboard = ControlSwitch.IsOn;
        changing = true;
        if (disk)
        {
            Mode.SelectedIndex = state.mode == 1 ? 0 : 1;
            if (state.mode != 1 && SourcePath.Text != state.path) SourcePath.Text = state.path;
        }
        if (!pending) DiskSwitch.IsOn = disk;
        DiskSwitch.IsEnabled = true;
        Mode.IsEnabled = SourcePath.IsEnabled = Browse.IsEnabled = Capacity.IsEnabled = !disk;
        Caption(Volumes, state.mode == 1 ? string.Join("   ", state.path.Select((letter, i) =>
            letter + ((state.flags & (1 << i)) != 0 ? Text(": 只读", ": RO") : Text(": 读写", ": RW")))) : "");
        string detecting = Text("等待识别", "Waiting for host");
        string cable = Text("请连接 USB 数据线", "Connect a USB cable");
        string connecting = Text("等待连接", "Waiting for connection");
        Caption(DiskStatus, diskError ?? (!disk ? "" :
            !connected ? cable :
            (state.flags & 0x100000) != 0 ? Text("切换前请先弹出磁盘", "Eject the disk before switching USB functions.") :
            detecting));
        ControlSwitch.IsEnabled = !game && !mirror;
        GameSwitch.IsEnabled = !keyboard;
        MirrorSwitch.IsEnabled = !keyboard && !display;
        DisplaySwitch.IsEnabled = !mirror;
        MicSwitch.IsEnabled = SpeakerSwitch.IsEnabled = CameraSwitch.IsEnabled = SerialSwitch.IsEnabled = NetSwitch.IsEnabled = true;
        bool active = connected && (game || keyboard);
        string disabled = Text("已关闭", "Off"), linked = Text("已连接", "Connected");
        Update(SerialState, serial ? (state.flags & 0x40000) != 0 ? linked : connecting : disabled);
        Update(NetState, sharing.IsCompleted && !sharing.Result
            ? net ? Text("网络共享失败", "Network sharing failed")
                : Text("无法关闭网络共享", "Could not stop sharing")
            : net ? network == true && sharing.IsCompleted ? linked : detecting : disabled);
        driver.Input(active ? game ? 5 : 4 : 3);
        Controller.Port = active && game ? driver : null;
        Input.Port = active && !game ? driver : null;
        bool ready = active && (state.flags & 0x20000) != 0;
        if (ready != (Keys.Visibility == Visibility.Visible || OpenPad.Visibility == Visibility.Visible))
        {
            Keys.Visibility = ready && !game ? Visibility.Visible : Visibility.Collapsed;
            OpenPad.Visibility = ready && game ? Visibility.Visible : Visibility.Collapsed;
            if (ready) OpenMode();
            else GoHome();
        }
        string message = connected ? connecting : cable;
        string waiting = connected ? Text("等待应用调用", "Waiting for an app") : cable;
        Update(MicState, !MicSwitch.IsOn ? disabled : (audioLive & 2) != 0 ? Text("录音中", "Recording") : waiting);
        Update(SpeakerState, !SpeakerSwitch.IsOn ? disabled : (audioLive & 1) != 0 ? Text("播放中", "Playing") : waiting);
        Update(CameraState, !camera ? disabled : connected && cameraLive ? Text("拍摄中", "Streaming") : waiting);
        Update(MirrorState, mirrorLive ? linked : mirror ? message : disabled);
        Update(DisplayState, Screen.Visibility == Visibility.Visible ? linked : display ? message : disabled);
        Update(State, keyboard ? ready ? linked : message : disabled);
        Update(GameState, game ? ready ? linked : message : disabled);
        Update(Connection, portError ?? (connected ? Text("USB 设备模式", "USB device mode") : Text("未连接到电脑", "No PC connected")));
        Enabled.IsOn = !disk && (state.flags & 0x10000) != 0;
        Enabled.IsEnabled = !disk;
        Warning.IsOpen = Enabled.IsOn;
        changing = false;
    }

    private string? diskError;
    private bool pending;

    private string ImagePath => SourcePath.Text.Trim();
    private int ImageMode => Path.GetExtension(ImagePath).ToLowerInvariant() switch
    {
        ".img" => 0,
        ".iso" => 2,
        _ => -1
    };

    private bool NewImage => ImageMode == 0 && !File.Exists(ImagePath);
    private void UpdateCapacity() => Capacity.Visibility = Mode.SelectedIndex == 1 && NewImage
        ? Visibility.Visible : Visibility.Collapsed;

    private async void Pick(object sender, RoutedEventArgs e)
    {
        var picker = new Microsoft.Windows.Storage.Pickers.FileOpenPicker(AppWindow.Id);
        picker.FileTypeFilter.Add(".img");
        picker.FileTypeFilter.Add(".iso");
        if (await picker.PickSingleFileAsync() is { } file)
        {
            diskError = null;
            SourcePath.Text = file.Path;
        }
    }

    private async void ToggleDisk(object sender, RoutedEventArgs e)
    {
        if (changing || pending) return;
        pending = true;
        diskError = null;
        try
        {
            if (!DiskSwitch.IsOn) { driver.Select(6); return; }
            if (Mode.SelectedIndex == 0)
            {
                var list = new ListView { SelectionMode = ListViewSelectionMode.Multiple, MaxHeight = 240 };
                foreach (var drive in DriveInfo.GetDrives())
                    if (drive.DriveType is DriveType.Fixed or DriveType.Removable && drive.IsReady)
                        list.Items.Add($"{drive.Name[..2]}  {drive.VolumeLabel}");
                var all = new Button { Content = Text("全选", "Select all") };
                all.Click += (_, _) => list.SelectAll();
                string notice = Text("系统卷和占用中的卷只读，其他卷可被写入或格式化。", "System and busy volumes are read-only. Other volumes can be written to or formatted.");
                var warning = new TextBlock { TextWrapping = TextWrapping.Wrap, Text = notice };
                var dialog = new ContentDialog
                {
                    XamlRoot = Root.XamlRoot,
                    Title = Text("选择本地卷", "Select local volumes"),
                    Content = new StackPanel { Spacing = 8, Children = { all, list, warning } },
                    PrimaryButtonText = Text("导出", "Export"),
                    IsPrimaryButtonEnabled = false,
                    CloseButtonText = Text("取消", "Cancel")
                };
                list.SelectionChanged += (_, _) =>
                {
                    int count = list.SelectedItems.Count;
                    dialog.IsPrimaryButtonEnabled = count is > 0 and <= 16;
                    warning.Text = count > 16 ? Text("最多选择 16 个卷", "Select up to 16 volumes") : notice;
                };
                if (await dialog.ShowAsync() == ContentDialogResult.Primary && DiskSwitch.IsEnabled)
                    driver.Mount(1, 0, new string(list.SelectedItems.Cast<string>().Select(s => s[0]).Order().ToArray()));
                return;
            }
            string path = ImagePath;
            int mode = ImageMode;
            if (!Path.IsPathFullyQualified(path) || path[1] != ':' || mode < 0)
                throw new ArgumentException(Text("镜像路径无效", "Invalid image path"));
            driver.Mount(mode, NewImage ? checked((int)Capacity.Value) : 0, char.ToUpperInvariant(path[0]) + path[1..]);
            UpdateCapacity();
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
