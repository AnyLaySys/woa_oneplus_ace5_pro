using System.Text.Json.Serialization;
namespace Modem.Core.Models;
public sealed class SimSlotInfo
{
    [JsonPropertyName("slot")]
    public int Slot { get; set; }
    [JsonPropertyName("active")]
    public bool Active { get; set; }
    [JsonPropertyName("present")]
    public bool Present { get; set; }
    [JsonPropertyName("ready")]
    public bool Ready { get; set; }
    [JsonPropertyName("iccid")]
    public string Iccid { get; set; } = "";
    [JsonPropertyName("carrier")]
    public string Carrier { get; set; } = "";
    [JsonPropertyName("rat")]
    public string Rat { get; set; } = "";
    [JsonPropertyName("signal_pct")]
    public int SignalPct { get; set; }
    [JsonPropertyName("ims_reg")]
    public int ImsReg { get; set; }
    public bool IsImsRegistered => ImsReg == 2;
}
public sealed class AudioStateInfo
{
    [JsonPropertyName("ready")]
    public bool Ready { get; set; }
    [JsonPropertyName("route")]
    public string Route { get; set; } = "earpiece";
    [JsonPropertyName("mute")]
    public bool Mute { get; set; }
}
public sealed class CallSession
{
    [JsonPropertyName("slot")]
    public int Slot { get; set; }
    [JsonPropertyName("call_id")]
    public int CallId { get; set; }
    [JsonPropertyName("state")]
    public string State { get; set; } = "unknown";
    [JsonPropertyName("state_code")]
    public int StateCode { get; set; }
    [JsonPropertyName("direction")]
    public string Direction { get; set; } = "unknown";
    [JsonPropertyName("mode")]
    public string Mode { get; set; } = "Voice";
    [JsonPropertyName("number")]
    public string Number { get; set; } = "";
    [JsonPropertyName("multiparty")]
    public bool Multiparty { get; set; }
    [JsonPropertyName("end_reason")]
    public int EndReason { get; set; }
    public bool IsIncoming => State is "incoming" or "waiting" or "setup" or "pre_alerting";
    public bool IsEnded => State == "ended";
    public bool IsActive => State == "active";
}
public sealed class ModemStateSnapshot
{
    [JsonPropertyName("active_slot")]
    public int ActiveSlot { get; set; }
    [JsonPropertyName("audio")]
    public AudioStateInfo Audio { get; set; } = new();
    [JsonPropertyName("sims")]
    public List<SimSlotInfo> Sims { get; set; } = new();
    [JsonPropertyName("calls")]
    public List<CallSession> Calls { get; set; } = new();
}
public sealed class IncomingSmsEvent
{
    [JsonPropertyName("slot")]
    public int Slot { get; set; }
    [JsonPropertyName("iccid")]
    public string Iccid { get; set; } = "";
    [JsonPropertyName("from")]
    public string From { get; set; } = "";
    [JsonPropertyName("text")]
    public string Text { get; set; } = "";
    [JsonPropertyName("timestamp")]
    public string Timestamp { get; set; } = "";
    [JsonPropertyName("ims")]
    public bool OnIms { get; set; }
    [JsonPropertyName("concat_ref")]
    public int ConcatRef { get; set; }
    [JsonPropertyName("concat_seq")]
    public int ConcatSeq { get; set; }
    [JsonPropertyName("concat_total")]
    public int ConcatTotal { get; set; }
}
public sealed class PipeCommandResult
{
    public bool Ok { get; init; }
    public string? Error { get; init; }
    public int CallId { get; init; }
    public int MsgId { get; init; }
    public int Parts { get; init; }
}
public sealed class SmsMessageRecord
{
    public long Id { get; set; }
    public string PeerNumber { get; set; } = "";
    public int SlotId { get; set; }
    public string Iccid { get; set; } = "";
    public string Carrier { get; set; } = "";
    public bool IsOutgoing { get; set; }
    public bool IsBlocked { get; set; }
    public string Body { get; set; } = "";
    public DateTimeOffset CreatedAt { get; set; } = DateTimeOffset.Now;
    public bool IsRead { get; set; }
    public string DeliveryStatus { get; set; } = "sent";
    public int TotalParts { get; set; } = 1;
    public int ReceivedParts { get; set; } = 1;
}
public sealed class ConversationSummary
{
    public string PeerNumber { get; set; } = "";
    public string DisplayName { get; set; } = "";
    public long ContactId { get; set; }
    public string LastBody { get; set; } = "";
    public DateTimeOffset LastTime { get; set; }
    public int LastSlotId { get; set; }
    public string LastCarrier { get; set; } = "";
    public int UnreadCount { get; set; }
    public bool IsPinned { get; set; }
}
public sealed class CallLogEntry
{
    public long Id { get; set; }
    public string Number { get; set; } = "";
    public string DisplayName { get; set; } = "";
    public long ContactId { get; set; }
    public int SlotId { get; set; }
    public string Iccid { get; set; } = "";
    public string Carrier { get; set; } = "";
    public string Direction { get; set; } = "outgoing";
    public string Mode { get; set; } = "Voice";
    public DateTimeOffset StartedAt { get; set; } = DateTimeOffset.Now;
    public int DurationSeconds { get; set; }
    public bool IsBlocked { get; set; }
}
public sealed class ContactEntry
{
    public long Id { get; set; }
    public string Name { get; set; } = "";
    public string PhoneNumber { get; set; } = "";
    public IReadOnlyList<string> AdditionalNumbers { get; set; } = [];
    public IEnumerable<string> PhoneNumbers => AdditionalNumbers.Prepend(PhoneNumber);
    public int PreferredSlot { get; set; } = -1;
    public string Notes { get; set; } = "";
}
