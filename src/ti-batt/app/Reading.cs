using System.ComponentModel;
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
    private double middle, span;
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
            SetChart(null);
            return;
        }
        if (samples.Count != 0 && now - samples[^1].Time < 1000) return;

        samples.RemoveAll(point => now - point.Time > 300_000);
        samples.Add((now, clock, sample.Value));
        double low = samples.Min(point => point.Value);
        double high = samples.Max(point => point.Value);
        span = Math.Max(high - low, minimumSpan);
        middle = (low + high) / 2;
        string range = $"最低 {Format(low)} · 最高 {Format(high)}";
        SetChart(note is null ? range : $"{note}\n{range}");
    }

    internal Point Position(int index, double width, double height)
    {
        if (samples.Count == 1) return new Point((index == 0 ? 110 : 118) * width / 120, height / 2);
        var sample = samples[index];
        double fraction = (double)(sample.Time - samples[0].Time) / (samples[^1].Time - samples[0].Time);
        return new Point((2 + 116 * fraction) * width / 120, (0.5 - 0.8 * (sample.Value - middle) / span) * height);
    }

    internal string Format(double amount) => $"{amount.ToString(format)} {unit}";

    private void SetChart(string? description)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Samples)));
        if (details == description) return;
        details = description;
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Details)));
    }
}
