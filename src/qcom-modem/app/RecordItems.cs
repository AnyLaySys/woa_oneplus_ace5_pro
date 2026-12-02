using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Modem.Core.Models;
namespace Modem.App;
internal sealed class CallHistoryItem(CallLogEntry call, bool selecting, Func<string, string> resolveRegion, FrameworkElement? marker = null, string query = "")
{
    private string? _detailLabel;
    public CallLogEntry Call { get; } = call;
    public FrameworkElement? Marker { get; } = marker;
    public Visibility ActionsVisibility => selecting ? Visibility.Collapsed : Visibility.Visible;
    public string DisplayName => Call.DisplayName;
    public string Number => Call.Number;
    public string NumberLabel => string.IsNullOrWhiteSpace(Number) ? "未知号码" : Number;
    public double DirectionAngle => Call.Direction is "incoming" or "missed" ? 135 : -45;
    public string DirectionLabel => Call.IsBlocked ? "已拦截来电" : Call.Direction switch { "incoming" => "来电", "missed" => "未接来电", _ => "去电" };
    public Style DirectionStyle => (Style)Application.Current.Resources[Call.Direction switch
    {
        "missed" => "MissedCallDirectionStyle",
        "incoming" => "IncomingCallDirectionStyle",
        _ => "OutgoingCallDirectionStyle"
    }];
    public string SimLabel => $"SIM {Call.SlotId + 1}";
    public string Query { get; } = query;
    public string NetworkLabel => string.Join(" · ", new[] { Call.Carrier, Call.Mode.Equals("Voice", StringComparison.OrdinalIgnoreCase) ? "语音通话" : Call.Mode }.Where(value => value.Length > 0));
    public string DetailLabel => _detailLabel ??= FormatDetailLabel();
    public Visibility DetailVisibility => DetailLabel.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    private string FormatDetailLabel()
    {
        string region = resolveRegion(Number);
        if (string.IsNullOrWhiteSpace(DisplayName) || DisplayName == NumberLabel) return region;
        return region.Length == 0 ? DisplayName : $"{region} · {DisplayName}";
    }
    public string TimeLabel => RecordTime.Format(Call.StartedAt);
    public string ExactTimeLabel => Call.StartedAt.LocalDateTime.ToString("yyyy-MM-dd HH:mm:ss");
    public IReadOnlyList<string> Recordings { get; init; } = [];
    public Visibility RecordingVisibility => Recordings.Count == 0 ? Visibility.Collapsed : Visibility.Visible;
    public string DurationLabel
    {
        get
        {
            if (Call.DurationSeconds <= 0) return Call.Direction == "missed" ? "" : "未接通";
            var duration = TimeSpan.FromSeconds(Call.DurationSeconds);
            return duration.TotalHours >= 1 ? $"{(int)duration.TotalHours}:{duration.Minutes:D2}:{duration.Seconds:D2}"
                : $"{duration.Minutes}:{duration.Seconds:D2}";
        }
    }
}
internal sealed class ConversationItem(ConversationSummary conversation, FrameworkElement marker, bool recipient = false, string query = "")
{
    public ConversationSummary Conversation { get; } = conversation;
    public FrameworkElement Marker { get; } = marker;
    public string DisplayName => Conversation.DisplayName;
    public string Query { get; } = query;
    public string Preview => SearchHighlight.Preview(Conversation.LastBody, Query);
    public string TimeLabel => recipient ? "" : RecordTime.Format(Conversation.LastTime);
    public string SimLabel => recipient ? Conversation.LastCarrier : $"SIM {Conversation.LastSlotId + 1}";
    public Visibility PinVisibility => Conversation.IsPinned ? Visibility.Visible : Visibility.Collapsed;
}
internal static class RecordTime
{
    public static string Format(DateTimeOffset timestamp)
    {
        DateTime local = timestamp.LocalDateTime;
        DateTime today = DateTime.Today;
        if (local.Date == today) return $"今天 {local:HH:mm}";
        if (local.Date == today.AddDays(-1)) return $"昨天 {local:HH:mm}";
        return local.Year == today.Year ? $"{local:MM-dd HH:mm}" : $"{local:yyyy-MM-dd HH:mm}";
    }
}
