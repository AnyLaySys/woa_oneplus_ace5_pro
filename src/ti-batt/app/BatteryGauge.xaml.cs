using WinRT;
using System.ComponentModel;
using System.Numerics;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Composition;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Hosting;
using Microsoft.UI.Xaml.Media;
using Windows.UI;
using Windows.UI.ViewManagement;

namespace Battery.App;

public sealed partial class BatteryGauge : UserControl
{
    private readonly UISettings settings = new();
    private readonly AccessibilitySettings accessibility = new();
    private readonly InsetClip fillClip;
    private readonly PowerSettingCallback powerCallback;
    private nint powerRegistration;
    private bool saver;
    private int? level;
    private bool charging;
    private bool full;
    private bool rendered;

    public BatteryGauge()
    {
        powerCallback = OnPowerSettingChanged;
        InitializeComponent();
        var visual = ElementCompositionPreview.GetElementVisual(FillLayer);
        fillClip = visual.Compositor.CreateInsetClip();
        visual.Clip = fillClip;
        ActualThemeChanged += (_, _) => Draw(false);
        Loaded += (_, _) =>
        {
            var setting = new Guid("550E8400-E29B-41D4-A716-446655440000");
            var subscription = new PowerSubscription { Callback = powerCallback };
            uint error = PowerSettingRegisterNotification(ref setting, 2, ref subscription, out powerRegistration);
            if (error != 0) throw new Win32Exception((int)error);
            settings.AnimationsEnabledChanged += OnAnimationsChanged;
            settings.ColorValuesChanged += OnColorsChanged;
            Draw(false);
        };
        Unloaded += (_, _) =>
        {
            PowerSettingUnregisterNotification(powerRegistration);
            powerRegistration = 0;
            settings.AnimationsEnabledChanged -= OnAnimationsChanged;
            settings.ColorValuesChanged -= OnColorsChanged;
        };
    }

    internal void Update(int? percent, bool isCharging, bool isFull)
    {
        if (rendered && (level, charging, full) == (percent, isCharging, isFull)) return;
        level = percent;
        charging = isCharging;
        full = isFull;
        Draw(true);
    }

    private uint OnPowerSettingChanged(nint context, uint type, nint setting)
    {
        if (type == 0x8013 && setting != 0 && Marshal.ReadInt32(setting, 16) == 4)
        {
            int value = Marshal.ReadInt32(setting, 20);
            DispatcherQueue.TryEnqueue(() =>
            {
                if (!IsLoaded) return;
                saver = value is 1 or 2;
                Draw(true);
            });
        }
        return 0;
    }

    private void OnAnimationsChanged(UISettings sender, UISettingsAnimationsEnabledChangedEventArgs args) => QueueDraw();
    private void OnColorsChanged(UISettings sender, object args) => QueueDraw();

    private void QueueDraw() => DispatcherQueue.TryEnqueue(() =>
    {
        if (IsLoaded) Draw(false);
    });

    private void Draw(bool animate)
    {
        animate &= rendered && IsLoaded && XamlRoot?.IsHostVisible == true && settings.AnimationsEnabled;
        bool dark = ActualTheme == ElementTheme.Dark;
        bool valid = level.HasValue;
        bool low = level <= 20;
        var green = dark ? Color.FromArgb(255, 145, 219, 170) : Color.FromArgb(255, 22, 113, 61);
        uint color = !valid ? 0x73777F : saver ? (dark ? 0xF3C36Au : 0x825500) :
            charging ? (dark ? 0x91DBAAu : 0x16713D) : low ? (dark ? 0xFFB4ABu : 0xB3261E) :
            dark ? 0xF0F1F3u : 0x202226;
        var face = Color.FromArgb(255, (byte)(color >> 16), (byte)(color >> 8), (byte)color);
        var ink = dark ? Color.FromArgb(255, 24, 28, 30) : Colors.White;
        var track = dark ? Color.FromArgb(255, 55, 59, 65) : Color.FromArgb(255, 224, 227, 232);
        var text = dark ? Colors.White : Color.FromArgb(255, 32, 34, 38);
        if (accessibility.HighContrast)
        {
            face = text = settings.GetColorValue(UIColorType.Foreground);
            ink = track = settings.GetColorValue(UIColorType.Background);
        }

        FillLayer.BackgroundTransition.Duration = animate ? TimeSpan.FromMilliseconds(240) : TimeSpan.Zero;
        if (FillLayer.Background is not SolidColorBrush current || current.Color != face)
        {
            FillLayer.Background = new SolidColorBrush(face);
        }
        FilledNumber.Foreground = new SolidColorBrush(ink);
        StateIcon.Fill = new SolidColorBrush(!accessibility.HighContrast && valid && charging ? green : face);
        Track.Background = new SolidColorBrush(track);
        EmptyNumber.Foreground = Terminal.Background = new SolidColorBrush(text);
        string number = level?.ToString() ?? "—";
        if (EmptyNumber.Text != number)
        {
            EmptyNumber.Text = FilledNumber.Text = number;
            Fade(EmptyNumber, 1, animate, 0.7f);
            Fade(FilledNumber, 1, animate, 0.7f);
        }

        float fraction = valid ? (full ? 1 : level!.Value / 100f) : 0;
        float inset = (float)Body.Width * (1 - fraction);
        if (animate)
        {
            var animation = fillClip.Compositor.CreateScalarKeyFrameAnimation();
            animation.Duration = TimeSpan.FromMilliseconds(420);
            animation.InsertKeyFrame(1, inset, fillClip.Compositor.CreateCubicBezierEasingFunction(new Vector2(0.2f, 0), Vector2.One));
            fillClip.StartAnimation(nameof(fillClip.RightInset), animation);
        }
        else
        {
            fillClip.StopAnimation(nameof(fillClip.RightInset));
            fillClip.RightInset = inset;
        }

        string? icon = !valid ? "UnavailableIcon" : charging ? "ChargingIcon" : saver ? "SaverIcon" : low ? "LowIcon" : null;
        if (icon is not null) StateIcon.Data = Resources[icon].As<PathIconSource>().Data;
        Fade(StateIcon, icon is not null ? 1 : 0, animate);
        Fade(Terminal, icon is null ? 1 : 0, animate);
        string status = !valid ? "电池信息不可用" : charging ? "正在充电" : saver ? "节能模式" :
            low ? "电量偏低" : full || level == 100 ? "已充满" : "未充电";
        AutomationProperties.SetName(this, valid ? $"电池电量 {level}%，{status}" : status);
        rendered = true;
    }

    private static void Fade(UIElement element, float opacity, bool animate, float? from = null)
    {
        var visual = ElementCompositionPreview.GetElementVisual(element);
        if (animate)
        {
            var animation = visual.Compositor.CreateScalarKeyFrameAnimation();
            animation.Duration = TimeSpan.FromMilliseconds(200);
            if (from.HasValue) animation.InsertKeyFrame(0, from.Value);
            animation.InsertKeyFrame(1, opacity);
            visual.StartAnimation(nameof(visual.Opacity), animation);
        }
        else
        {
            visual.StopAnimation(nameof(visual.Opacity));
            visual.Opacity = opacity;
        }
    }

    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    private delegate uint PowerSettingCallback(nint context, uint type, nint setting);

    [StructLayout(LayoutKind.Sequential)]
    private struct PowerSubscription
    {
        public PowerSettingCallback Callback;
        public nint Context;
    }

    [DllImport("PowrProf.dll")]
    private static extern uint PowerSettingRegisterNotification(ref Guid setting, uint flags, ref PowerSubscription recipient, out nint registration);

    [DllImport("PowrProf.dll")]
    private static extern uint PowerSettingUnregisterNotification(nint registration);
}
