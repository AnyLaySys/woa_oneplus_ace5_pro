using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Input;
using Windows.Foundation;

namespace Battery.App;

public sealed partial class TrendLine : UserControl
{
    public static readonly DependencyProperty SeriesProperty = DependencyProperty.Register(
        nameof(Series), typeof(Reading), typeof(TrendLine),
        new PropertyMetadata(null, (element, args) =>
        {
            var chart = (TrendLine)element;
            if (args.OldValue is Reading previous) previous.PropertyChanged -= chart.Update;
            if (chart.IsLoaded && args.NewValue is Reading current) current.PropertyChanged += chart.Update;
            chart.ClearSelection();
            chart.Draw();
        }));

    public Reading? Series
    {
        get => (Reading?)GetValue(SeriesProperty);
        set => SetValue(SeriesProperty, value);
    }

    private readonly PathFigure figure = new() { IsFilled = false };
    private readonly List<BezierSegment> segments = [];
    private XamlRoot? host;
    private long? selectedTime;
    private uint? activePointer;

    public TrendLine()
    {
        InitializeComponent();
        Curve.Data = new PathGeometry { Figures = { figure } };
        Plot.SizeChanged += (_, _) => Draw();
        Loaded += (_, _) =>
        {
            host = XamlRoot;
            host.Changed += HostChanged;
            if (Series is not null) Series.PropertyChanged += Update;
            Draw();
        };
        Unloaded += (_, _) =>
        {
            host!.Changed -= HostChanged;
            host = null;
            if (Series is not null) Series.PropertyChanged -= Update;
            Plot.ReleasePointerCaptures();
            ClearSelection();
        };
    }

    private void HostChanged(XamlRoot sender, XamlRootChangedEventArgs args) => Draw();

    private void Update(object? sender, PropertyChangedEventArgs args)
    {
        if (args.PropertyName == nameof(Reading.Samples)) Draw();
    }

    private void Draw()
    {
        if (host?.IsHostVisible != true) return;
        var samples = Series?.Samples;
        StartTime.Text = samples is { Count: > 1 } ? samples[0].Clock.ToString("HH:mm:ss") : "";
        EndTime.Text = samples is { Count: > 0 } ? samples[^1].Clock.ToString("HH:mm:ss") : "";
        if (samples is not { Count: > 0 } || Plot.ActualWidth <= 0 || Plot.ActualHeight <= 0)
        {
            figure.Segments.Clear();
            ClearSelection();
            return;
        }

        var path = figure.Segments;
        int count = Math.Max(2, samples.Count);
        while (path.Count >= count) path.RemoveAt(path.Count - 1);
        var previous = figure.StartPoint = Position(0);
        for (int i = 1; i < count; i++)
        {
            if (segments.Count < i) segments.Add(new BezierSegment());
            var segment = segments[i - 1];
            if (path.Count < i) path.Add(segment);
            var next = Position(i);
            double mid = (previous.X + next.X) / 2;
            segment.Point1 = new Point(mid, previous.Y);
            segment.Point2 = new Point(mid, next.Y);
            segment.Point3 = next;
            previous = next;
        }
        ShowSelection();
    }

    private Point Position(int index) => Series!.Position(index, Plot.ActualWidth, Plot.ActualHeight);

    private void BeginInspect(object sender, PointerRoutedEventArgs args)
    {
        if (activePointer is not null || Series?.Samples is not { Count: > 0 }) return;
        if (args.Pointer.PointerDeviceType == PointerDeviceType.Mouse && !args.GetCurrentPoint(Plot).Properties.IsLeftButtonPressed) return;
        if (!Plot.CapturePointer(args.Pointer)) return;
        activePointer = args.Pointer.PointerId;
        Inspect(args.GetCurrentPoint(Plot).Position.X);
        args.Handled = true;
    }

    private void MoveInspect(object sender, PointerRoutedEventArgs args)
    {
        if (activePointer != args.Pointer.PointerId) return;
        Inspect(args.GetCurrentPoint(Plot).Position.X);
        args.Handled = true;
    }

    private void EndInspect(object sender, PointerRoutedEventArgs args)
    {
        if (activePointer != args.Pointer.PointerId) return;
        activePointer = null;
        Plot.ReleasePointerCapture(args.Pointer);
        args.Handled = true;
    }

    private void Inspect(double x)
    {
        if (Series?.Samples is not { Count: > 0 } samples || Plot.ActualWidth <= 0) return;
        int index = Enumerable.Range(0, samples.Count).MinBy(i => Math.Abs(Position(i).X - x));
        selectedTime = samples[index].Time;
        ShowSelection();
    }

    private void ShowSelection()
    {
        if (selectedTime is not long time || Series is null) return;
        for (int i = 0; i < Series.Samples.Count; i++)
        {
            var sample = Series.Samples[i];
            if (sample.Time != time) continue;
            var point = Position(Series.Samples.Count == 1 ? 1 : i);
            Cursor.X1 = Cursor.X2 = point.X;
            Cursor.Y2 = Plot.ActualHeight;
            Canvas.SetLeft(Marker, point.X - Marker.Width / 2);
            Canvas.SetTop(Marker, point.Y - Marker.Height / 2);
            Cursor.Visibility = Marker.Visibility = Inspector.Visibility = Visibility.Visible;
            Readout.Text = $"{sample.Clock:HH:mm:ss} · {Series.Format(sample.Value)}";
            Inspector.MaxWidth = Plot.ActualWidth;
            Inspector.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
            Canvas.SetLeft(Inspector, Math.Clamp(point.X - Inspector.DesiredSize.Width / 2, 0, Math.Max(0, Plot.ActualWidth - Inspector.DesiredSize.Width)));
            Canvas.SetTop(Inspector, Math.Max(0, point.Y - Inspector.DesiredSize.Height - 8));
            return;
        }
        ClearSelection();
    }

    private void ClearSelection()
    {
        selectedTime = null;
        if (Cursor is not null) Cursor.Visibility = Marker.Visibility = Inspector.Visibility = Visibility.Collapsed;
    }
}
