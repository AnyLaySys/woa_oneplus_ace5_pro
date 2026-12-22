using System.Numerics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Windows.Foundation;
using static USB.App.MainWindow;

namespace USB.App;

public sealed partial class InputPad : UserControl
{
    private enum Gesture { Tap, Move, Drag, Pair, Lift, Scroll, Zoom }
    private readonly DispatcherTimer hold = new() { Interval = TimeSpan.FromMilliseconds(300) };
    private readonly Dictionary<uint, Point> fingers = [];
    private readonly List<(RepeatButton Key, string Normal, string Shifted)> symbols = [];
    private readonly ToggleButton caps = new();
    internal UsbDriver? Port;
    private Gesture gesture;
    private Point last;
    private double distance;
    private ulong started;
    private byte mods;
    internal event Action? Back;

    public InputPad()
    {
        InitializeComponent();
        Hint.Text = Text("单指移动 · 轻点左键 · 长按拖动\n双指滚动 · 轻点右键 · 捏合缩放",
            "Slide to move · Tap to click · Hold to drag\nTwo fingers to scroll, right-click or pinch to zoom");
        hold.Tick += (_, _) =>
        {
            hold.Stop();
            gesture = Gesture.Drag;
            Feedback();
            Mouse();
        };
        foreach (var dot in Touches.Children)
        {
            dot.CenterPoint = new Vector3(20, 20, 0);
            dot.OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(110) };
            dot.ScaleTransition = new Vector3Transition { Duration = TimeSpan.FromMilliseconds(140) };
        }
        Layout();
    }

    private void Layout()
    {
        int index = 0;
        Grid row = Row();
        Key("Esc", 41);
        for (int i = 1; i <= 12; i++)
        {
            if (i == 7)
            {
                var close = new Button();
                close.Click += (_, _) => Back?.Invoke();
                string back = Text("返回主页", "Back to home");
                ToolTipService.SetToolTip(close, back);
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(close, back);
                Add(close, "", 1);
            }
            Key($"F{i}", (byte)(57 + i));
        }
        Key("Del", 76);
        row = Row();
        Symbols("`1234567890-=", "~!@#$%^&*()_+", [53,30,31,32,33,34,35,36,37,38,39,45,46]);
        Key("Back", 42, 2);
        row = Row();
        Key("Tab", 43, 1.5);
        Letters("QWERTYUIOP");
        Symbols("[]\\", "{}|", [47,48,49], 1.5);
        row = Row();
        Add(caps, "Caps", 1.75);
        Letters("ASDFGHJKL");
        Symbols(";'", ":\"", [51,52]);
        Key("Enter", 40, 2.25);
        row = Row();
        Modifier("Shift", 2, 2.25);
        Letters("ZXCVBNM");
        Symbols(",./", "<>?", [54,55,56]);
        Column(.75);
        Key("↑", 82);
        Column(1);
        row = Row();
        Modifier("Ctrl", 1);
        Modifier("Win", 8);
        Modifier("Alt", 4);
        Key(" ", 44, 6.25);
        Key("End", 77, 2);
        Key("←", 80);
        Key("↓", 81);
        Key("→", 79);

        Grid Row()
        {
            var grid = new Grid();
            Grid.SetRow(grid, index++);
            Keyboard.Children.Add(grid);
            return grid;
        }

        void Column(double width) => row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(width, GridUnitType.Star) });

        void Add(ButtonBase key, string label, double width)
        {
            key.Content = new Viewbox { StretchDirection = StretchDirection.DownOnly, Child = new TextBlock { Text = label, FontSize = 16 } };
            key.ScaleTransition = new Vector3Transition { Duration = TimeSpan.FromMilliseconds(85) };
            key.RegisterPropertyChangedCallback(ButtonBase.IsPressedProperty, static (sender, _) =>
            {
                var button = (ButtonBase)sender;
                button.CenterPoint = new Vector3((float)button.ActualWidth / 2, (float)button.ActualHeight / 2, 0);
                button.Scale = button.IsPressed ? new Vector3(.91f, .91f, 1) : Vector3.One;
            });
            key.Padding = new Thickness(2);
            key.Margin = new Thickness(1);
            key.MinWidth = key.MinHeight = 0;
            key.HorizontalAlignment = HorizontalAlignment.Stretch;
            key.VerticalAlignment = VerticalAlignment.Stretch;
            Grid.SetColumn(key, row.ColumnDefinitions.Count);
            Column(width);
            row.Children.Add(key);
        }

        void Modifier(string name, byte bit, double width = 1.25)
        {
            var key = new ToggleButton();
            key.Click += (_, _) =>
            {
                mods ^= bit;
                Port?.Send([3, mods]);
                if (bit == 2) Labels();
            };
            Add(key, name, width);
        }

        RepeatButton Key(string label, byte code, double width = 1)
        {
            var key = new RepeatButton { Delay = 180, Interval = 30 };
            key.Click += (_, _) => Port?.Send([1, (byte)(caps.IsChecked == true && code is >= 4 and <= 29 ? 2 : 0), code]);
            Add(key, label, width);
            return key;
        }

        void Letters(string letters)
        {
            foreach (char c in letters) Key(c.ToString(), (byte)(c - 'A' + 4));
        }

        void Symbols(string normal, string shifted, byte[] codes, double endWidth = 1)
        {
            for (int i = 0; i < codes.Length; i++)
                symbols.Add((Key(normal[i].ToString(), codes[i], i == codes.Length - 1 ? endWidth : 1), normal[i].ToString(), shifted[i].ToString()));
        }
    }

    private void Labels()
    {
        foreach (var (key, normal, shifted) in symbols)
            ((TextBlock)((Viewbox)key.Content).Child).Text = (mods & 2) != 0 ? shifted : normal;
    }

    internal void Reset()
    {
        Cancel();
        caps.IsChecked = false;
        if (mods == 0) return;
        mods = 0;
        Port?.Send([3, 0]);
        foreach (Grid row in Keyboard.Children)
            foreach (var key in row.Children)
                if (key is ToggleButton toggle) toggle.IsChecked = false;
        Labels();
    }

    private void Resize(object sender, SizeChangedEventArgs e)
    {
        bool wide = e.NewSize.Width > e.NewSize.Height;
        var split = new GridLength(73.0 / 27, GridUnitType.Star);
        Surface.ColumnDefinitions[0].Width = wide ? split : new GridLength(0);
        Surface.RowDefinitions[0].Height = wide ? new GridLength(0) : split;
        Grid.SetRowSpan(Keyboard, wide ? 2 : 1);
        Grid.SetColumnSpan(Keyboard, wide ? 1 : 2);
    }

    private void Mouse(int x = 0, int y = 0, int wheel = 0, int button = 0, bool zoom = false) =>
        Port?.Send([2, (byte)(gesture == Gesture.Drag ? 1 : button), (byte)x, (byte)y, (byte)wheel, (byte)(zoom ? 1 : 0)]);

    private static double Distance(Point a, Point b) => Math.Sqrt(Math.Pow(a.X - b.X, 2) + Math.Pow(a.Y - b.Y, 2));

    private Point Center(out double span)
    {
        var a = fingers.Values.First();
        var b = fingers.Values.Last();
        span = Distance(a, b);
        return new Point((a.X + b.X) / 2, (a.Y + b.Y) / 2);
    }

    private void Feedback(bool moving = false)
    {
        int i = 0;
        foreach (var point in fingers.Values)
        {
            var dot = Touches.Children[i++];
            dot.Translation = new Vector3((float)point.X - 20, (float)point.Y - 20, 0);
            if (moving) continue;
            dot.Scale = gesture == Gesture.Drag ? new Vector3(1.4f, 1.4f, 1) : Vector3.One;
            dot.Opacity = gesture == Gesture.Drag ? .55 : .3;
        }
        if (moving) return;
        Guide.Opacity = fingers.Count == 0 ? 1 : .3;
        for (; i < Touches.Children.Count; i++)
        {
            Touches.Children[i].Opacity = 0;
            Touches.Children[i].Scale = new Vector3(.55f, .55f, 1);
        }
    }

    private void Press(object sender, PointerRoutedEventArgs e)
    {
        if (fingers.Count == 2 || !Pad.CapturePointer(e.Pointer)) return;
        var point = e.GetCurrentPoint(Pad);
        started = point.Timestamp;
        fingers[point.PointerId] = point.Position;
        if (fingers.Count == 1)
        {
            gesture = Gesture.Tap;
            last = point.Position;
            hold.Start();
        }
        else
        {
            hold.Stop();
            bool drag = gesture == Gesture.Drag;
            gesture = Gesture.Pair;
            if (drag) Mouse();
            last = Center(out distance);
        }
        Feedback();
        e.Handled = true;
    }

    private void Move(object sender, PointerRoutedEventArgs e)
    {
        uint id = e.Pointer.PointerId;
        if (!fingers.ContainsKey(id)) return;
        e.Handled = true;
        var point = e.GetCurrentPoint(Pad).Position;
        fingers[id] = point;
        Feedback(true);
        if (fingers.Count == 1)
        {
            if (gesture is Gesture.Tap or Gesture.Lift)
            {
                if (Distance(point, last) <= 3) return;
                hold.Stop();
                gesture = Gesture.Move;
            }
            int x = (int)Math.Round((point.X - last.X) * 2);
            int y = (int)Math.Round((point.Y - last.Y) * 2);
            if (x == 0 && y == 0) return;
            last = new Point(last.X + x / 2.0, last.Y + y / 2.0);
            int steps = Math.Max(Math.Abs(x), Math.Abs(y)) / 128 + 1;
            for (; steps > 0; steps--)
            {
                Mouse(x / steps, y / steps);
                x -= x / steps;
                y -= y / steps;
            }
            return;
        }
        var center = Center(out double span);
        if (gesture == Gesture.Pair)
        {
            double spread = Math.Abs(span - distance) - Distance(center, last);
            if (Math.Abs(spread) < 6) return;
            gesture = spread > 0 ? Gesture.Zoom : Gesture.Scroll;
        }
        bool zoom = gesture == Gesture.Zoom;
        double step = zoom ? Math.Max(12, distance * .12) : 18;
        int ticks = Math.Clamp((int)((zoom ? span - distance : last.Y - center.Y) / step), -127, 127);
        if (ticks == 0) return;
        if (zoom) distance += ticks * step;
        else last.Y -= ticks * step;
        Mouse(wheel: ticks, zoom: zoom);
    }

    private void Release(object sender, PointerRoutedEventArgs e)
    {
        if (!fingers.Remove(e.Pointer.PointerId)) return;
        Feedback();
        e.Handled = true;
        hold.Stop();
        if (fingers.Count == 1)
        {
            gesture = gesture == Gesture.Pair ? Gesture.Lift : Gesture.Move;
            last = fingers.Values.First();
        }
        else if (gesture == Gesture.Drag) Cancel();
        else if (gesture is Gesture.Tap or Gesture.Lift && e.GetCurrentPoint(Pad).Timestamp - started < 300000)
        {
            Mouse(button: gesture == Gesture.Tap ? 1 : 2);
            Mouse();
        }
    }

    private void Lost(object sender, PointerRoutedEventArgs e)
    {
        if (fingers.ContainsKey(e.Pointer.PointerId)) Cancel();
    }

    private void Cancel()
    {
        hold.Stop();
        if (fingers.Count != 0)
        {
            fingers.Clear();
            Feedback();
        }
        if (gesture != Gesture.Drag) return;
        gesture = Gesture.Move;
        Mouse();
    }
}
