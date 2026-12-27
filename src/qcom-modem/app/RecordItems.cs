using System.ComponentModel;
using System.Globalization;
using Microsoft.UI.Xaml;
using Modem.Core.Models;
using Modem.Core.Sms;
using Modem.Core.Storage;
namespace Modem.App;
internal abstract class RecordItem(object entry, object key, bool selecting, bool selected, AvatarSpec avatar, string peerNumber, long contactId, string displayLabel) : INotifyPropertyChanged
{
    private bool _selected = selected;
    protected bool Selecting { get; } = selecting;
    public event PropertyChangedEventHandler? PropertyChanged;
    protected void NotifyPropertyChanged(string name) => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
    public object Entry { get; } = entry;
    public object Key { get; } = key;
    public AvatarSpec Avatar { get; } = avatar;
    public string PeerNumber { get; } = peerNumber;
    public long ContactId { get; } = contactId;
    public bool IsSelected
    {
        get => _selected;
        set
        {
            if (_selected == value) return;
            _selected = value;
            NotifyPropertyChanged(nameof(IsSelected));
        }
    }
    public Visibility CheckVisibility => Selecting ? Visibility.Visible : Visibility.Collapsed;
    public Visibility AvatarVisibility => Selecting ? Visibility.Collapsed : Visibility.Visible;
    public Visibility ActionsVisibility => Selecting ? Visibility.Collapsed : Visibility.Visible;
    public string CheckLabel => "选择 " + displayLabel;
    public string AvatarLabel => "更换头像 " + displayLabel;
}
internal sealed class CallHistoryItem(CallLogEntry call, bool selecting, bool selected, Func<string, string> resolveRegion, AvatarSpec avatar = default, string query = "")
    : RecordItem(call, PhoneDatabase.NormalizePhoneNumber(call.Number) is { Length: > 0 } number ? number : call.Id, selecting, selected, avatar, call.Number, call.ContactId, call.DisplayName)
{
    private string? _detailLabel;
    public CallLogEntry Call { get; } = call;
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
internal sealed class ConversationItem(ConversationSummary conversation, bool selecting, bool selected, AvatarSpec avatar, bool recipient = false, string query = "")
    : RecordItem(conversation, PhoneDatabase.NormalizePeer(conversation.PeerNumber), selecting, selected, avatar, conversation.PeerNumber, conversation.ContactId, conversation.DisplayName)
{
    public ConversationSummary Conversation { get; } = conversation;
    public string DisplayName => Conversation.DisplayName;
    public string Query { get; } = query;
    public string Preview => SearchHighlight.Preview(Conversation.LastBody, Query);
    public string TimeLabel => recipient ? "" : RecordTime.Format(Conversation.LastTime);
    public string SimLabel => recipient ? Conversation.LastCarrier : $"SIM {Conversation.LastSlotId + 1}";
    public Visibility PinVisibility => Conversation.IsPinned ? Visibility.Visible : Visibility.Collapsed;
    public bool CanPickAvatar => !Selecting && !recipient;
    public Visibility UnreadVisibility => !Selecting && !recipient && Conversation.UnreadCount > 0 ? Visibility.Visible : Visibility.Collapsed;
    public string UnreadText => Conversation.UnreadCount > 99 ? "99+" : Conversation.UnreadCount.ToString(CultureInfo.CurrentCulture);
    public string UnreadHelpText => !recipient && Conversation.UnreadCount > 0 ? $"{Conversation.UnreadCount} 条未读信息" : "";
    public void ClearUnread()
    {
        if (Conversation.UnreadCount == 0) return;
        Conversation.UnreadCount = 0;
        NotifyPropertyChanged(nameof(UnreadVisibility));
        NotifyPropertyChanged(nameof(UnreadText));
        NotifyPropertyChanged(nameof(UnreadHelpText));
    }
}
internal sealed class MessageItem(SmsMessageRecord message, string query, bool animate = false)
{
    private bool _parsed;
    private IReadOnlyList<string> _codes = [];
    private string _codeLabel = "";
    private SmsCarrierCard? _carrierCard;
    public SmsMessageRecord Message { get; } = message;
    public string Query { get; } = query;
    public bool Animate { get; set; } = animate;
    public bool ShowOriginal { get; set; }
    public IReadOnlyList<string> Codes { get { EnsureParsed(); return _codes; } }
    public string CodeLabel { get { EnsureParsed(); return _codeLabel; } }
    public SmsCarrierCard? CarrierCard { get { EnsureParsed(); return _carrierCard; } }
    private void EnsureParsed()
    {
        if (_parsed) return;
        _parsed = true;
        if (Message.IsOutgoing || Message.DeliveryStatus is "receiving" or "incomplete") return;
        var codes = SmsPickupCode.Find(Message.Body);
        if (codes.Count > 0) { _codes = codes; _codeLabel = "取件码"; return; }
        if (SmsVerificationCode.Find(Message.Body) is { } verification) { _codes = new[] { verification }; _codeLabel = "验证码"; return; }
        _carrierCard = SmsCarrierCard.Parse(Message.PeerNumber, Message.Body);
    }
}
internal sealed class ContactItem(ContactEntry contact, bool selecting, bool selected, AvatarSpec avatar, string query = "")
    : RecordItem(contact, contact.Id, selecting, selected, avatar, contact.PhoneNumber, contact.Id, contact.Name)
{
    public ContactEntry Contact { get; } = contact;
    public string Name => Contact.Name;
    public string Query { get; } = query;
    public string DetailLabel => string.Join(" · ", Contact.PhoneNumbers) + Contact.PreferredSlot switch { 0 => " · 默认 SIM1", 1 => " · 默认 SIM2", _ => "" };
}
internal sealed class BlockedPeerItem(string peer, string name, AvatarSpec avatar, string query)
{
    public string Peer { get; } = peer;
    public string DisplayName { get; } = name;
    public AvatarSpec Avatar { get; } = avatar;
    public string Query { get; } = query;
    public string DetailLabel => PhoneDatabase.IsBlockedPrefix(Peer) ? "拦截以 " + Peer[..^1] + " 开头的号码" : DisplayName == Peer ? "" : Peer;
    public Visibility DetailVisibility => DetailLabel.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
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
