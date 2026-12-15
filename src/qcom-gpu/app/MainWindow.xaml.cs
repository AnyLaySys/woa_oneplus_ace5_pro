using System.Globalization;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text;
using Microsoft.Graphics.Canvas.Text;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;
using Windows.Graphics;
using Windows.System.Power;

namespace ScrOff.App;

public sealed partial class MainWindow : Window
{
    private const uint SettingsControl = 0x22e090;
    private const uint ReadControl = 0x226094;
    private const uint FontControl = 0x22e0a4;
    private const int FontNameBytes = 512;
    private const int FontHeaderBytes = FontNameBytes + 3 * sizeof(uint);
    private const string InfoFontKey = @"HKEY_CURRENT_USER\Software\WoA\ScrOff";
    private const int PanelWidth = 1264;
    private const int PanelHeight = 2780;
    private const int PreviewScale = 2;
    private readonly bool chinese = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    private WriteableBitmap? preview;
    private readonly uint[] pixels = new uint[(PanelWidth / PreviewScale) * (PanelHeight / PreviewScale)];
    private AodScene? scene;
    private int sceneSize, sceneStyle;
    private int savedFont;
    private int savedInfoFont;
    private bool ready;
    private bool nativeFont;
    private readonly DispatcherTimer fontTimer = new() { Interval = TimeSpan.FromMilliseconds(200) };

    public MainWindow()
    {
        InitializeComponent();
        Title = TitleLabel.Text = Text("息屏", "ScrOff");
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico"));
        var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary).WorkArea;
        double scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
        bool wide = area.Width > area.Height;
        int width = Math.Min((int)((wide ? 900 : 500) * scale), area.Width);
        int height = Math.Min((int)((wide ? 620 : 820) * scale), area.Height);
        AppWindow.MoveAndResize(new RectInt32(area.X + (area.Width - width) / 2, area.Y + (area.Height - height) / 2, width, height));

        PreviewTitle.Text = Text("时钟预览", "Clock preview");
        DisplayTitle.Text = Text("息屏显示", "Always-on display");
        ClockTitle.Text = Text("时钟外观", "Clock appearance");
        LayoutTitle.Text = Text("显示布局", "Display layout");
        SizeTitle.Text = Text("时钟字号（%）", "Clock size (%)");
        ResetSize.Content = Text("重置", "Reset");
        AutomationProperties.SetName(ResetSize, Text("重置字号为 100%", "Reset font size to 100%"));
        AutomationProperties.SetName(ClockSize, Text("时钟字号", "Clock size"));
        AutomationProperties.SetName(SizeInput, SizeTitle.Text);
        AutomationProperties.SetName(Enabled, DisplayTitle.Text);
        Enabled.OnContent = Text("开启", "On");
        Enabled.OffContent = Text("关闭", "Off");
        ClockStyle.Header = Text("时钟样式", "Clock style");
        ClockStyle.ItemsSource = chinese ? new[] { "横排", "竖排", "像素" } : new[] { "Horizontal", "Stacked", "Pixel" };
        Position.Header = Text("显示位置", "Position");
        Position.ItemsSource = chinese ? new[] { "自动", "中上", "居中", "中下" } :
            new[] { "Auto", "Upper middle", "Center", "Lower middle" };
        Orientation.Header = Text("显示方向", "Orientation");
        Orientation.ItemsSource = chinese ? new[] { "竖屏", "横屏" } : new[] { "Portrait", "Landscape" };
        ClockFont.Header = Text("时钟字体", "Clock font");
        InfoFont.Header = Text("日期与星期字体", "Date and weekday font");
        var families = CanvasTextFormat.GetSystemFontFamilies().Order(StringComparer.CurrentCultureIgnoreCase).ToList();
        var header = new byte[FontHeaderBytes];
        uint driverAtlasVersion = Control(FontControl, null, header) ? BitConverter.ToUInt32(header, 0) : 0;
        nativeFont = driverAtlasVersion >= AodScene.Version;
        if (driverAtlasVersion == 0)
        {
            var legacy = new byte[FontNameBytes + 12 * 64 * 64];
            if (Control(FontControl, null, legacy)) legacy.AsSpan(0, FontNameBytes).CopyTo(header.AsSpan(12));
        }
        string family = Encoding.Unicode.GetString(header, 12, FontNameBytes).Split('\0', 2)[0];
        int FindFamily(string name)
        {
            if (name.Length == 0) name = "Segoe UI";
            int index = families.IndexOf(name);
            if (index < 0)
            {
                index = families.Count;
                families.Add(name);
            }
            return index;
        }
        savedFont = FindFamily(family);
        string infoFamily = Registry.GetValue(InfoFontKey, "InformationFont", "Segoe UI") as string ?? "Segoe UI";
        savedInfoFont = FindFamily(infoFamily);
        ClockFont.ItemsSource = families;
        ClockFont.SelectedIndex = savedFont;
        ClockFont.IsEnabled = nativeFont;
        InfoFont.ItemsSource = families;
        InfoFont.SelectedIndex = savedInfoFont;
        InfoFont.IsEnabled = nativeFont;
        AutomationProperties.SetName(ClockPreview, Text("时钟预览", "Clock preview"));
        ShowDate.Content = Text("显示日期", "Show date");
        ShowWeekday.Content = Text("显示星期", "Show weekday");
        ShowBattery.Content = Text("显示电量", "Show battery");
        byte[] buffer = new byte[9 * sizeof(uint)];
        bool connected = Control(ReadControl, null, buffer);
        if (!connected)
        {
            buffer = new byte[7 * sizeof(uint)];
            connected = Control(ReadControl, null, buffer);
            if (!connected)
            {
                buffer = new byte[6 * sizeof(uint)];
                connected = Control(ReadControl, null, buffer);
            }
        }
        ClockSize.IsEnabled = SizeInput.IsEnabled = connected && buffer.Length >= 7 * sizeof(uint);
        ShowWeekday.IsEnabled = ShowBattery.IsEnabled = connected && nativeFont && buffer.Length == 9 * sizeof(uint);
        var settings = MemoryMarshal.Cast<byte, uint>(buffer.AsSpan());
        Enabled.IsOn = connected && settings[0] != 0;
        ClockStyle.SelectedIndex = connected ? (int)Math.Clamp(settings[1], 0, 2) : 0;
        Brightness.Value = connected ? Math.Clamp(settings[2], 1, 100) : 1;
        ShowDate.IsChecked = !connected || settings[3] != 0;
        Position.SelectedIndex = PositionIndex(settings[4]);
        Orientation.SelectedIndex = (int)Math.Min(settings[5], 1);
        ClockSize.Value = ClockSize.IsEnabled ? Math.Clamp(settings[6], (uint)ClockSize.Minimum, (uint)ClockSize.Maximum) : 100;
        ShowBattery.IsChecked = ShowBattery.IsEnabled && settings[7] != 0;
        ShowWeekday.IsChecked = ShowWeekday.IsEnabled && settings[8] != 0;
        fontTimer.Tick += (_, _) => ApplyFont();
        PowerManager.RemainingChargePercentChanged += BatteryChanged;
        PowerManager.BatteryStatusChanged += BatteryChanged;
        PowerManager.PowerSupplyStatusChanged += BatteryChanged;
        PowerManager.EnergySaverStatusChanged += BatteryChanged;
        Closed += (_, _) =>
        {
            if (fontTimer.IsEnabled) ApplyFont();
            PowerManager.RemainingChargePercentChanged -= BatteryChanged;
            PowerManager.BatteryStatusChanged -= BatteryChanged;
            PowerManager.PowerSupplyStatusChanged -= BatteryChanged;
            PowerManager.EnergySaverStatusChanged -= BatteryChanged;
        };
        ready = true;
        ApplyFont();
        if (!connected) SetStatus(Text("息屏驱动尚未就绪。", "The display driver is unavailable."));
        else if (!nativeFont) SetStatus(Text("更新显示驱动后可使用清晰字体、电量与星期显示。", "Update the display driver for sharp fonts, battery and weekday display."));
    }

    private string Text(string zh, string en) => chinese ? zh : en;

    private void SetStatus(string value)
    {
        Status.Text = value;
        Status.Visibility = value.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
    }

    private static int PositionIndex(uint value) => value switch { 2 => 1, 1 => 2, 3 => 3, _ => 0 };

    private static uint PositionValue(int index) => index switch { 1 => 2u, 2 => 1u, 3 => 3u, _ => 0u };

    private void BatteryChanged(object? sender, object args) => DispatcherQueue.TryEnqueue(UpdatePreview);

    private void LayoutChanged(object sender, SizeChangedEventArgs args)
    {
        bool wide = args.NewSize.Width > args.NewSize.Height;
        SettingsRow.Height = new GridLength(wide ? 0 : 1, GridUnitType.Star);
        SettingsColumn.Width = new GridLength(wide ? 1 : 0, GridUnitType.Star);
        Grid.SetRow(SettingsPane, wide ? 0 : 1);
        Grid.SetColumn(SettingsPane, wide ? 1 : 0);
    }

    private void ResetFontSize(object sender, RoutedEventArgs args) => ClockSize.Value = 100;

    private void SizeInputChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (!ready) return;
        if (!double.IsNaN(args.NewValue)) ClockSize.Value = Math.Round(args.NewValue);
        sender.Value = ClockSize.Value;
    }

    private void Changed(object sender, RoutedEventArgs args)
    {
        if (!ready) return;
        UpdatePreview();
        Span<uint> settings =
        [
            Enabled.IsOn ? 1u : 0u, (uint)ClockStyle.SelectedIndex, (uint)Brightness.Value,
            ShowDate.IsChecked == true ? 1u : 0u, PositionValue(Position.SelectedIndex), (uint)Orientation.SelectedIndex, (uint)ClockSize.Value,
            ShowBattery.IsChecked == true ? 1u : 0u, ShowWeekday.IsChecked == true ? 1u : 0u
        ];
        SetStatus(Control(SettingsControl, MemoryMarshal.AsBytes(settings[..(ShowBattery.IsEnabled ? 9 : ClockSize.IsEnabled ? 7 : 6)]).ToArray(), null)
            ? ""
            : Text("无法将设置写入显示驱动。", "Could not save the settings to the display driver."));
        if (scene is null || sceneSize != ClockSize.Value || sceneStyle != ClockStyle.SelectedIndex)
        {
            fontTimer.Stop();
            fontTimer.Start();
        }
    }

    private void FontChanged(object sender, RoutedEventArgs args)
    {
        if (ready && ClockFont.SelectedIndex >= 0 && InfoFont.SelectedIndex >= 0 &&
            (ClockFont.SelectedIndex != savedFont || InfoFont.SelectedIndex != savedInfoFont)) ApplyFont();
    }

    private void ApplyFont()
    {
        fontTimer.Stop();
        int selection = ClockFont.SelectedIndex;
        int infoSelection = InfoFont.SelectedIndex;
        try
        {
            string infoFamily = (string)InfoFont.SelectedItem;
            string clockFamily = (string)ClockFont.SelectedItem;
            int size = (int)ClockSize.Value, style = ClockStyle.SelectedIndex;
            var nextScene = AodScene.Create(clockFamily, infoFamily, size, style);
            if (nativeFont && !Control(FontControl, nextScene.Serialize(clockFamily, size, style), null))
                throw new InvalidOperationException();
            if (nativeFont && infoSelection != savedInfoFont) Registry.SetValue(InfoFontKey, "InformationFont", infoFamily);
            savedFont = selection;
            savedInfoFont = infoSelection;
            scene = nextScene;
            sceneSize = size;
            sceneStyle = style;
            UpdatePreview();
            SetStatus("");
        }
        catch (Exception ex) when (ex is COMException or ArgumentException or InvalidOperationException or IOException or UnauthorizedAccessException)
        {
            ready = false;
            ClockFont.SelectedIndex = savedFont;
            InfoFont.SelectedIndex = savedInfoFont;
            ready = true;
            SetStatus(Text("无法应用此字体。", "Could not apply this font."));
        }
    }

    private void UpdatePreview()
    {
        SizeInput.Value = ClockSize.Value;
        ResetSize.IsEnabled = ClockSize.IsEnabled && ClockSize.Value != 100;
        Brightness.Header = Text("息屏亮度", "AOD brightness") + $" · {(int)Brightness.Value}%";
        bool landscape = Orientation.SelectedIndex == 1;
        int width = landscape ? PanelHeight : PanelWidth, height = landscape ? PanelWidth : PanelHeight;
        if (preview?.PixelWidth != width / PreviewScale)
            ClockPreview.Source = preview = new WriteableBitmap(width / PreviewScale, height / PreviewScale);
        if (scene is not { } current) return;
        int percent = PowerManager.RemainingChargePercent;
        var status = PowerManager.BatteryStatus;
        AodVisibility visibility = 0;
        if (ShowDate.IsChecked == true) visibility |= AodVisibility.Date;
        if (ShowWeekday.IsChecked == true) visibility |= AodVisibility.Weekday;
        if (ShowBattery.IsChecked == true)
        {
            visibility |= AodVisibility.Battery;
            if (percent is < 0 or > 100 || status == BatteryStatus.NotPresent) visibility |= AodVisibility.InvalidBattery;
            else
            {
                if (status == BatteryStatus.Charging && PowerManager.PowerSupplyStatus != PowerSupplyStatus.NotPresent)
                    visibility |= AodVisibility.Charging;
                if (percent <= 20) visibility |= AodVisibility.Low;
                if (PowerManager.EnergySaverStatus == EnergySaverStatus.On) visibility |= AodVisibility.Saver;
            }
        }
        current.Render(pixels, width, height, PreviewScale, Math.Max(0, Position.SelectedIndex - 1),
            visibility, DateTime.Now, Math.Clamp(percent, 0, 100));
        using Stream stream = preview.PixelBuffer.AsStream();
        stream.Write(MemoryMarshal.AsBytes(pixels.AsSpan()));
        preview.Invalidate();
    }

    private static bool Control(uint code, byte[]? input, byte[]? output)
    {
        using SafeFileHandle handle = CreateFile(@"\\.\QcomGpu", 0xc0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
        int outputSize = output?.Length ?? 0;
        return !handle.IsInvalid && DeviceIoControl(handle, code, input, input?.Length ?? 0,
            output, outputSize, out int count, IntPtr.Zero) && count == outputSize;
    }

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr window);

    [DllImport("kernel32.dll", EntryPoint = "CreateFileW", CharSet = CharSet.Unicode)]
    private static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(SafeFileHandle handle, uint code, byte[]? input, int inputSize,
        [Out] byte[]? output, int outputSize, out int bytes, IntPtr overlapped);
}
