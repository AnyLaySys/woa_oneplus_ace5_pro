using System.Buffers.Binary;
using System.Numerics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.UI;
using static USB.App.MainWindow;

namespace USB.App;

public sealed partial class Gamepad : UserControl
{
    private readonly byte[] report = new byte[13];
    private event Action? Resetting;
    private readonly SolidColorBrush accent = new(Windows.UI.Color.FromArgb(255, 15, 123, 206));
    internal event Action? Back;
    internal UsbLink? Port;

    public Gamepad()
    {
        InitializeComponent();
        report[0] = 4;
        Home.Click += (_, _) => Back?.Invoke();
        ResetButton.Click += (_, _) => Reset();
        ToolTipService.SetToolTip(Home, Text("返回主页", "Back to home"));
        ToolTipService.SetToolTip(ResetButton, Text("松开所有按键", "Release all controls"));
        View.Child = new FontIcon { Glyph = "\uE8C8" };
        Bind(View, "View", null, 32);
        Key(Menu, "☰", 16);
        Key(Guide, "◎", 1024);
        Key(LB, "LB", 256);
        Key(RB, "RB", 512);
        Trigger(LT, "LT", 3);
        Trigger(RT, "RT", 4);
        Key(L3, "L3", 64);
        Key(R3, "R3", 128);
        Stick(Left, "L", 5);
        Stick(Right, "R", 9);
        DirectionPad();
        FaceKey("A", 4096, HorizontalAlignment.Center, VerticalAlignment.Bottom, 0x13864e);
        FaceKey("B", 8192, HorizontalAlignment.Right, VerticalAlignment.Center, 0xc63640);
        FaceKey("X", 16384, HorizontalAlignment.Left, VerticalAlignment.Center, 0x2067cd);
        FaceKey("Y", 32768, HorizontalAlignment.Center, VerticalAlignment.Top, 0xa46a00);
    }

    private void DirectionPad()
    {
        var cross = new Grid { TranslationTransition = new Vector3Transition { Duration = TimeSpan.FromMilliseconds(75) } };
        var pad = new Border { Child = cross, Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent), BorderThickness = new Thickness(0) };
        Directions.Children.Add(pad);
        cross.Children.Add(new Image { Source = new BitmapImage(new Uri("ms-appx:///Assets/DPad.png")) });
        var source = new BitmapImage(new Uri("ms-appx:///Assets/DPadActive.png"));
        var lights = new Image[4];
        for (int i = 0; i < lights.Length; i++)
        {
            lights[i] = new Image
            {
                Source = source, Opacity = 0,
                OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(70) },
                Rotation = i switch { 0 => 0, 1 => 180, 2 => -90, _ => 90 }
            };
            lights[i].SizeChanged += (sender, e) => ((Image)sender).CenterPoint = new Vector3((float)e.NewSize.Width / 2, (float)e.NewSize.Height / 2, 0);
            cross.Children.Add(lights[i]);
        }
        Bind(pad, Text("十字方向键", "D-pad"), (x, y) =>
        {
            int bits = 0;
            if (Math.Max(Math.Abs(x), Math.Abs(y)) > .18)
            {
                if (Math.Abs(x) > Math.Abs(y) * .42) bits |= x > 0 ? 8 : 4;
                if (Math.Abs(y) > Math.Abs(x) * .42) bits |= y > 0 ? 2 : 1;
            }
            if ((report[1] & 15) == bits) return;
            report[1] = (byte)((report[1] & 240) | bits);
            for (int i = 0; i < lights.Length; i++) lights[i].Opacity = (bits >> i) & 1;
            cross.Translation = new Vector3((bits >> 3) - ((bits >> 2) & 1), ((bits >> 1) & 1) - (bits & 1), 0) * 2;
        });
    }

    private static TextBlock Label(string name) => new()
    {
        Text = name, FontSize = 20, TextAlignment = TextAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold
    };

    private void FaceKey(string name, int mask, HorizontalAlignment x, VerticalAlignment y, int color)
    {
        var key = new Border
        {
            Background = new SolidColorBrush(Color.FromArgb(255, (byte)(color >> 16), (byte)(color >> 8), (byte)color)),
            CornerRadius = new CornerRadius(200),
            HorizontalAlignment = x,
            VerticalAlignment = y
        };
        Face.SizeChanged += (_, e) => key.Width = key.Height = e.NewSize.Width * .39;
        Key(key, name, mask);
        ((TextBlock)key.Child).FontSize = 26;
        ((TextBlock)key.Child).Foreground = new SolidColorBrush(Microsoft.UI.Colors.White);
        Face.Children.Add(key);
    }

    private void Key(Border key, string name, int mask)
    {
        key.Child = Label(name);
        Bind(key, name, null, mask);
    }

    private void Trigger(Border key, string name, int offset)
    {
        var bar = new Border { Background = accent, Opacity = .4, HorizontalAlignment = HorizontalAlignment.Left, Width = 0 };
        key.Child = new Grid { Children = { bar, Label(name) } };
        Bind(key, name, (x, _) =>
        {
            double value = Math.Clamp((x + 1) * .56, 0, 1);
            report[offset] = (byte)Math.Round(value * 255);
            bar.Width = value * Math.Max(0, key.ActualWidth - 2);
        });
    }

    private void Stick(Grid area, string name, int offset)
    {
        var label = Label(name);
        label.Foreground = new SolidColorBrush(Microsoft.UI.Colors.White);
        var knob = new Border { Background = accent, CornerRadius = new CornerRadius(200), Child = label };
        var stick = new Border { CornerRadius = new CornerRadius(200), Child = knob };
        area.Children.Add(stick);
        area.SizeChanged += (_, e) => knob.Width = knob.Height = e.NewSize.Width * .38;
        Bind(stick, name, (x, y) =>
        {
            double radius = Math.Sqrt(x * x + y * y);
            double scale = radius < .06 ? 0 : 1 / Math.Max(.64, radius);
            x *= scale;
            y *= scale;
            BinaryPrimitives.WriteInt16LittleEndian(report.AsSpan(offset), (short)Math.Round(x * 32767));
            BinaryPrimitives.WriteInt16LittleEndian(report.AsSpan(offset + 2), (short)Math.Round(-y * 32767));
            knob.Translation = new Vector3((float)x, (float)y, 0) * (float)area.ActualWidth * .3f;
        });
    }

    private void Bind(Border key, string name, Action<double, double>? axis, int mask = 0)
    {
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(key, name);
        key.ManipulationMode = ManipulationModes.None;
        key.OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(70) };
        uint? owner = null;
        key.Child.IsHitTestVisible = false;
        key.PointerPressed += (_, e) =>
        {
            if (owner != null) key.ReleasePointerCaptures();
            if (!key.CapturePointer(e.Pointer)) return;
            owner = e.Pointer.PointerId;
            Apply(e);
        };
        if (axis != null) key.PointerMoved += (_, e) =>
        {
            if (owner == e.Pointer.PointerId)
            {
                if (e.Pointer.IsInContact) Apply(e);
                else Release(key, e);
            }
        };
        key.PointerReleased += Release;
        key.PointerCanceled += Release;
        key.PointerCaptureLost += Release;
        Resetting += () =>
        {
            if (owner == null) return;
            owner = null;
            key.ReleasePointerCaptures();
            Apply(null);
        };

        void Release(object sender, PointerRoutedEventArgs e)
        {
            if (owner != e.Pointer.PointerId) return;
            owner = null;
            Apply(null);
        }

        void Apply(PointerRoutedEventArgs? e)
        {
            bool down = e != null;
            if (key.Parent != Directions) key.Opacity = down ? .65 : 1;
            if (axis == null)
            {
                int index = mask < 256 ? 1 : 2;
                byte bit = (byte)(mask < 256 ? mask : mask >> 8);
                if (down) report[index] |= bit;
                else report[index] &= (byte)~bit;
            }
            else
            {
                if (e == null) axis(key == LT || key == RT ? -1 : 0, 0);
                else
                {
                    var p = e.GetCurrentPoint(key).Position;
                    axis(2 * p.X / key.ActualWidth - 1, 2 * p.Y / key.ActualHeight - 1);
                }
            }
            Port?.Send((byte[])report.Clone());
        }
    }

    internal void Reset() => Resetting?.Invoke();

    private void Resize(object sender, SizeChangedEventArgs e)
    {
        Reset();
        double w = e.NewSize.Width, h = e.NewSize.Height;
        bool wide = w > h * 1.3;
        double cell = wide ? w / 4 : w / 2;
        double limit = Math.Max(0, wide ? h : (h - 12) / 2);
        double size = Math.Min(cell * .90, limit * (wide ? .84 : 1));
        double face = Math.Min(cell * .98, limit);
        double top = Math.Max(0, (h - face - size - 24) / 2);
        double inner = wide ? 1.5 * cell : cell - size / 2 - 4;
        Place(Left, cell / 2, top, size);
        Place(Face, w - cell / 2, top, face);
        Place(Directions, inner, h - top - size, size);
        Place(Right, w - inner, h - top - size, size);

        void Place(Grid area, double center, double y, double diameter)
        {
            area.Width = area.Height = diameter;
            double x = center - diameter / 2;
            Canvas.SetLeft(area, x);
            Canvas.SetTop(area, y);
        }
    }
}
