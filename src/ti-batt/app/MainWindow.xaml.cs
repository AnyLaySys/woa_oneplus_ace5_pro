using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.Windows.AppNotifications;
using Microsoft.Windows.AppNotifications.Builder;
using Windows.Graphics;

namespace Battery.App;

public sealed partial class MainWindow : Window
{
    private const uint Detect = 8;
    private const uint BypassMode = 64;
    private const uint FastModes = 2 | 4;
    private readonly (ToggleButton Button, uint Mode, string NotificationLabel)[] options;
    private ChargeDevice? device;
    private ChargeDevice.Snapshot state;
    private (uint Connection, uint Mode) notified;
    private AppNotificationManager? notifications;
    private (uint Connection, uint Mode, uint Supported, string Text)? pendingNotification;
    private uint notificationSupported;
    private string? notificationText;
    private uint notificationSequence;
    private bool updatingNotification;
    private int refreshQueued;
    private bool exiting;
    private bool? portraitLayout;
    private readonly DisplayAreaWatcher displayWatcher = DisplayArea.CreateWatcher();

    public Reading[] Readings { get; } =
    [
        new("电池温度", "°C", "F1", 2),
        new("USB 输入电压", "V", "F2", 0.5),
        new("电池电压", "V", "F2", 0.15),
        new("电池净电流", "A", "F2", 0.35),
        new("电池净功率", "W", "F2", 2),
        new("剩余容量", "mAh", "F0", 100, "双电芯串联，按单电芯口径换算")
    ];

    public MainWindow()
    {
        InitializeComponent();
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        Root.ActualThemeChanged += (_, _) => UpdateTitleBarTheme();
        UpdateTitleBarTheme();
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico"));
        options =
        [
            (Normal, 1, "慢充"),
            (Ufcs, 4, "融合"),
            (Vooc, 2, "超闪"),
            (Bypass, BypassMode, "旁路")
        ];
        var work = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary).WorkArea;
        double scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
        int width = Math.Min((int)(720 * scale), work.Width);
        int height = Math.Min((int)(612 * scale), work.Height);
        AppWindow.MoveAndResize(new RectInt32(work.X + (work.Width - width) / 2, work.Y + (work.Height - height) / 2, width, height));
        displayWatcher.Updated += (_, _) => DispatcherQueue.TryEnqueue(UpdateDashboard);
        displayWatcher.Start();
        AppWindow.Changed += (_, args) =>
        {
            if (args.DidPositionChange) UpdateDashboard();
        };
        AppWindow.Closing += (_, args) =>
        {
            if (exiting) return;
            args.Cancel = true;
            AppWindow.Hide();
        };
        Closed += (_, _) =>
        {
            displayWatcher.Stop();
            device?.Dispose();
        };
        UpdateDashboard();
    }

    internal void Start(AppNotificationManager? manager)
    {
        notifications = manager;
        Connect();
    }

    internal void OpenWindow()
    {
        AppWindow.Show();
        Activate();
        SetForegroundWindow(WinRT.Interop.WindowNative.GetWindowHandle(this));
    }

    private void UpdateTitleBarTheme()
    {
        bool dark = Root.ActualTheme == ElementTheme.Dark;
        var titleBar = AppWindow.TitleBar;
        titleBar.ButtonBackgroundColor = titleBar.ButtonInactiveBackgroundColor = Colors.Transparent;
        titleBar.ButtonForegroundColor = dark ? Colors.White : Colors.Black;
        titleBar.ButtonInactiveForegroundColor = dark ? Colors.LightGray : Colors.Gray;
    }

    private void ResizeDashboard(object sender, SizeChangedEventArgs args) => UpdateDashboard();

    private void UpdateDashboard()
    {
        if (Dashboard is null || options is null) return;
        var bounds = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary).OuterBounds;
        bool portrait = bounds.Height > bounds.Width;
        Dashboard.MinHeight = Math.Max(portrait ? 560 : 517, Viewport.ActualHeight - 16);
        if (portraitLayout == portrait) return;
        portraitLayout = portrait;
        Dashboard.Margin = portrait ? new Thickness(8, 0, 8, 8) : new Thickness(16, 0, 16, 16);
        Dashboard.ColumnSpacing = portrait ? 0 : 12;
        Dashboard.ColumnDefinitions[0].MinWidth = portrait ? 0 : Gauge.Width + 24;
        Dashboard.RowSpacing = portrait ? 12 : 0;
        OverviewRow.Height = portrait ? GridLength.Auto : new GridLength(1, GridUnitType.Star);
        ChartsRow.Height = portrait ? new GridLength(1, GridUnitType.Star) : new GridLength(0);
        ChartsColumn.Width = portrait ? new GridLength(0) : new GridLength(2, GridUnitType.Star);
        Grid.SetColumn(Charts, portrait ? 0 : 1);
        Grid.SetRow(Charts, portrait ? 1 : 0);
        OverviewCard.Padding = new Thickness(portrait ? 8 : 12);
        Overview.ColumnSpacing = portrait ? 8 : 0;
        GaugeColumn.Width = portrait ? new GridLength(Gauge.Width) : new GridLength(1, GridUnitType.Star);
        ButtonsColumn.Width = portrait ? new GridLength(1, GridUnitType.Star) : new GridLength(0);
        GaugeRow.Height = portrait ? GridLength.Auto : new GridLength(1, GridUnitType.Star);
        ButtonsRow.Height = portrait ? new GridLength(0) : GridLength.Auto;
        Grid.SetRow(ProtocolButtons, portrait ? 0 : 2);
        Grid.SetColumn(ProtocolButtons, portrait ? 1 : 0);
        ProtocolButtons.VerticalAlignment = portrait ? VerticalAlignment.Bottom : VerticalAlignment.Stretch;
        ProtocolButtons.Margin = portrait ? new Thickness(0, 0, 0, 8) : new Thickness(0);
        ProtocolButtons.ColumnSpacing = portrait ? 4 : 0;
        ProtocolButtons.RowDefinitions.Clear();
        ProtocolButtons.ColumnDefinitions.Clear();
        for (int i = 0; i < (portrait ? 2 : options.Length); i++)
            ProtocolButtons.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        for (int i = 0; i < (portrait ? 2 : 1); i++)
            ProtocolButtons.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        for (int i = 0; i < options.Length; i++)
        {
            var button = options[i].Button;
            Grid.SetRow(button, portrait ? i / 2 : i);
            Grid.SetColumn(button, portrait ? i % 2 : 0);
            button.FontSize = portrait ? 12 : 14;
            button.Padding = new Thickness(portrait ? 4 : 8, 6, portrait ? 4 : 8, 6);
        }
    }

    private void Connect(object? sender = null, RoutedEventArgs? args = null)
    {
        device?.Dispose();
        device = new ChargeDevice();
        if (device.Listen(QueueRefresh)) Refresh();
        else Disconnect();
    }

    private void QueueRefresh()
    {
        if (Interlocked.Exchange(ref refreshQueued, 1) != 0) return;
        DispatcherQueue.TryEnqueue(() =>
        {
            Interlocked.Exchange(ref refreshQueued, 0);
            if (!exiting && device is not null) Refresh();
        });
    }

    private void Refresh()
    {
        if (device is not null && device.Read(out state))
        {
            UpdateReadings();
            Render();
        }
        else Disconnect();
    }

    private void Disconnect()
    {
        device?.Dispose();
        device = null;
        state = default;
        UpdateReadings();
        Render("读取驱动失败");
    }

    private void UpdateReadings()
    {
        bool valid = state.Valid != 0;
        long now = Environment.TickCount64, sampleTime = (long)state.SampleTimeMs, usbTime = (long)state.UsbSampleTimeMs;
        var clock = DateTimeOffset.Now;
        var sampleClock = valid ? clock.AddMilliseconds(sampleTime - now) : clock;
        var usbClock = state.UsbMv != 0 ? clock.AddMilliseconds(usbTime - now) : clock;
        Readings[0].Update(sampleTime, sampleClock, valid ? (state.Temperature - 2731.5) / 10 : null);
        Readings[1].Update(usbTime, usbClock, state.UsbMv != 0 ? state.UsbMv / 1000.0 : null);
        Readings[2].Update(sampleTime, sampleClock, valid ? state.PackMv / 1000.0 : null);
        Readings[3].Update(sampleTime, sampleClock, valid ? state.PackMa / 1000.0 : null);
        Readings[4].Update(sampleTime, sampleClock, valid ? state.PackMv * (double)state.PackMa / 1_000_000 : null);
        Readings[5].Update(sampleTime, sampleClock, valid ? 2.0 * state.Remaining : null);
    }

    private void Select(object sender, RoutedEventArgs args)
    {
        foreach (var (button, mode, _) in options)
        {
            if (!ReferenceEquals(sender, button)) continue;
            SelectMode(state.Control.Connection, mode);
            return;
        }
    }

    private void SelectMode(uint connection, uint mode, bool showError = false)
    {
        var current = state.Control;
        string? error = connection == 0 || connection != current.Connection ? "充电器已变更" :
            (current.Supported & mode) == 0 ? "未能确认协议" :
            current.Busy != 0 ? "等待操作完成" : null;
        if (error is null && (current.Active != mode || (mode == BypassMode && current.Target != mode)))
        {
            if (device is not null && device.Request(connection, mode, out var control)) state.Control = control;
            else error = "切换协议失败";
        }
        if (error is not null && showError) OpenWindow();
        Render(error);
    }

    private void CheckOther(object sender, RoutedEventArgs args)
    {
        if (device is not null && device.Request(state.Control.Connection, Detect, out var control))
        {
            state.Control = control;
            Render();
        }
        else Render("检测协议失败");
    }

    internal void ActivateNotification(AppNotificationActivatedEventArgs args)
    {
        if (args.Arguments.TryGetValue("mode", out var action) && uint.TryParse(action, out uint mode) &&
            Array.Exists(options, option => option.Mode == mode) && args.Arguments.TryGetValue("connection", out var value) && uint.TryParse(value, out uint connection))
        {
            Refresh();
            SelectMode(connection, mode, true);
        }
        else OpenWindow();
    }

    private void Exit(object sender, RoutedEventArgs args)
    {
        exiting = true;
        Close();
    }

    private void Render(string? message = null)
    {
        var control = state.Control;
        foreach (var (button, mode, _) in options)
        {
            bool supported = (control.Supported & mode) != 0;
            button.IsEnabled = supported && control.Busy == 0;
            button.IsChecked = control.Active == mode;
            AutomationProperties.SetHelpText(button, supported ? "已确认支持" :
                (control.Tested & mode) != 0 ? "未检测到支持" : "尚未确认支持");
        }
        Probe.Visibility = control.Active is not (0 or BypassMode) && (control.Tested & FastModes) != FastModes ? Visibility.Visible : Visibility.Collapsed;
        Probe.IsEnabled = control.Busy == 0;
        Reconnect.Visibility = device is null ? Visibility.Visible : Visibility.Collapsed;

        string? active = Array.Find(options, option => option.Mode == control.Active).Button?.Content as string;
        string? charging = active is null ? null : $"正在{active}";
        Status.Text = message ?? (control.Connection == 0 ? "未连接至电源" :
            control.Busy == 1 ? "检测其他协议" : control.Busy == 2 ? "正在切换协议" :
            control.Active == BypassMode ? "正在旁路供电" : state.Hold == 3 ? "等待降温复充" : state.Hold == 2 ? "电池电量已满" : charging ?? "检测当前协议");
        bool activeSupply = charging is not null && control.Connection != 0 && control.Busy == 0 && (control.Active == BypassMode || state.Hold is not (2 or 3));
        bool chargingActive = activeSupply && control.Active != BypassMode;
        Gauge.Update(state.Valid != 0 ? (int)Math.Min(state.Soc, 100) : null, chargingActive, state.Hold == 2);
        var notificationKey = activeSupply ? (control.Connection, control.Active) : notified;
        string notificationTitle = activeSupply ? charging! : Status.Text;
        double? percentage = state.Valid != 0 && state.FullMah > 0 ? Math.Clamp(100.0 * state.Remaining / state.FullMah, 0, 100) : null;
        pendingNotification = notificationKey.Item1 != 0 ? (notificationKey.Item1, notificationKey.Item2,
            control.Connection == notificationKey.Item1 && control.Busy == 0 ? control.Supported : 0,
            percentage is double level ? $"{notificationTitle}  {level:F2}%" : notificationTitle) : null;
        UpdateNotification();
    }

    private async void UpdateNotification()
    {
        if (notifications is null || updatingNotification) return;
        updatingNotification = true;
        try
        {
            while (!exiting && pendingNotification is { } next)
            {
                pendingNotification = null;
                var key = (next.Connection, next.Mode);
                if (notified == key && notificationSupported == next.Supported && notificationText == next.Text) continue;
                if (notified != key || notificationSupported != next.Supported)
                {
                    var builder = new AppNotificationBuilder().AddText("{progressStatus}", new AppNotificationTextProperties().SetMaxLines(1));
                    foreach (var (_, mode, label) in options)
                        if ((next.Supported & mode) != 0)
                            builder.AddButton(new AppNotificationButton(label).AddArgument("mode", mode.ToString())
                                .AddArgument("connection", next.Connection.ToString()));
                    var toast = builder.BuildNotification();
                    toast.Tag = "mode";
                    toast.Group = "charge";
                    toast.SuppressDisplay = notified == key;
                    notificationSequence = 1;
                    toast.Progress = new AppNotificationProgressData(notificationSequence) { Status = next.Text };
                    notifications.Show(toast);
                    notified = key;
                    notificationSupported = next.Supported;
                }
                else
                    await notifications.UpdateAsync(new AppNotificationProgressData(++notificationSequence) { Status = next.Text }, "mode", "charge");
                notificationText = next.Text;
            }
        }
        catch (COMException) { pendingNotification = null; }
        finally { updatingNotification = false; }
    }

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint hwnd);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetForegroundWindow(nint hwnd);
}

