using System.ComponentModel;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;

namespace Battery.App;

public sealed class Reading(string label, string unit, string format, double minimumSpan, string? note = null) : INotifyPropertyChanged
{
    private readonly List<(long Time, DateTimeOffset Clock, double Value)> samples = [];
    private string value = "—";
    private string? details;

    public string Label { get; } = label;
    public string Value => value;
    public string? Details => details ?? note;
    public PointCollection Points { get; private set; } = [];
    internal IReadOnlyList<(long Time, DateTimeOffset Clock, double Value)> Samples => samples;
    public event PropertyChangedEventHandler? PropertyChanged;

    internal void Update(long now, DateTimeOffset clock, double? sample)
    {
        string text = sample is double reading ? Format(reading) : "—";
        if (value != text)
        {
            value = text;
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Value)));
        }
        if (sample is null)
        {
            if (samples.Count == 0) return;
            samples.Clear();
            SetChart([], null);
            return;
        }
        if (samples.Count != 0 && now - samples[^1].Time < 1000) return;

        samples.RemoveAll(point => now - point.Time > 300_000);
        samples.Add((now, clock, sample.Value));
        double low = samples.Min(point => point.Value);
        double high = samples.Max(point => point.Value);
        double span = Math.Max(high - low, minimumSpan);
        double middle = (low + high) / 2;
        long start = samples[0].Time;
        PointCollection points = [];
        if (start == now)
        {
            points.Add(new Point(110, 15));
            points.Add(new Point(118, 15));
        }
        else
        {
            foreach (var (time, _, amount) in samples)
                points.Add(new Point(2 + 116.0 * (time - start) / (now - start), 15 - 24 * (amount - middle) / span));
        }
        string range = $"最低 {Format(low)} · 最高 {Format(high)}";
        SetChart(points, note is null ? range : $"{note}\n{range}");
    }

    internal string Format(double amount) => $"{amount.ToString(format)} {unit}";

    private void SetChart(PointCollection points, string? description)
    {
        Points = points;
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Points)));
        if (details == description) return;
        details = description;
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Details)));
    }
}
