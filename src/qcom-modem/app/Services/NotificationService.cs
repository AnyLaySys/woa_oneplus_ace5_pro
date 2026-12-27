using System.Security;
using Microsoft.Windows.AppNotifications;
namespace Modem.App.Services;
public sealed class NotificationService : IDisposable
{
    private bool _registered;
    public event Action<string, int>? OpenConversationRequested;
    public event Action<string, int, string>? QuickReplySmsRequested;
    public event Action<int, int>? AnswerCallRequested;
    public event Action<int, int>? DeclineCallRequested;
    public void Initialize()
    {
        if (_registered) return;
        try
        {
            var mgr = AppNotificationManager.Default;
            mgr.NotificationInvoked += OnNotificationInvoked;
            mgr.Register();
            _registered = true;
        }
        catch
        {
        }
    }
    private void OnNotificationInvoked(AppNotificationManager sender, AppNotificationActivatedEventArgs args)
    {
        try
        {
            var map = ParseArgs(args.Argument);
            map.TryGetValue("action", out var action);
            int slot = map.TryGetValue("slot", out var sv) && int.TryParse(sv, out var s) ? s : 0;
            if (action == "reply_sms")
            {
                map.TryGetValue("peer", out var peer);
                args.UserInput.TryGetValue("replyText", out var text);
                if (!string.IsNullOrWhiteSpace(peer) && !string.IsNullOrWhiteSpace(text))
                {
                    QuickReplySmsRequested?.Invoke(peer, slot, text.Trim());
                }
            }
            else if (action == "open_sms")
            {
                map.TryGetValue("peer", out var peer);
                if (!string.IsNullOrWhiteSpace(peer))
                    OpenConversationRequested?.Invoke(peer, slot);
            }
            else if (action == "answer_call")
            {
                int cid = map.TryGetValue("call_id", out var cv) && int.TryParse(cv, out var c) ? c : 0;
                AnswerCallRequested?.Invoke(slot, cid);
            }
            else if (action == "decline_call")
            {
                int cid = map.TryGetValue("call_id", out var cv) && int.TryParse(cv, out var c) ? c : 0;
                DeclineCallRequested?.Invoke(slot, cid);
            }
        }
        catch { }
    }
    public void ShowSmsToast(string peerNumber, string displayName, int slotId, string carrier, string body)
    {
        if (!_registered) return;
        try
        {
            string simTag = string.IsNullOrWhiteSpace(carrier) ? $"SIM {slotId + 1}" : $"SIM {slotId + 1} · {carrier}";
            string title = SecurityElement.Escape(displayName);
            string sub = SecurityElement.Escape(simTag);
            string preview = SecurityElement.Escape(body.Length > 200 ? body[..200] + "…" : body);
            string launchArg = SecurityElement.Escape($"action=open_sms&peer={Uri.EscapeDataString(peerNumber)}&slot={slotId}");
            string replyArg = SecurityElement.Escape($"action=reply_sms&peer={Uri.EscapeDataString(peerNumber)}&slot={slotId}");
            string xml = $"""
                <toast launch="{launchArg}">
                  <visual>
                    <binding template="ToastGeneric">
                      <text>{title}</text>
                      <text>{preview}</text>
                      <text placement="attribution">{sub}</text>
                    </binding>
                  </visual>
                  <actions>
                    <input id="replyText" type="text" placeHolderContent="使用 {sub} 快捷回复..." />
                    <action content="发送" arguments="{replyArg}" activationType="foreground" hint-inputId="replyText" />
                  </actions>
                </toast>
                """;
            var notif = new AppNotification(xml)
            {
                Tag = $"sms_{slotId}_{peerNumber.GetHashCode():X8}",
                Group = "sms",
            };
            AppNotificationManager.Default.Show(notif);
        }
        catch { }
    }
    public void ShowIncomingCallToast(int slotId, int callId, string carrier, string number, string displayName)
    {
        if (!_registered) return;
        try
        {
            string simTag = string.IsNullOrWhiteSpace(carrier) ? $"SIM {slotId + 1}" : $"SIM {slotId + 1} · {carrier}";
            string title = SecurityElement.Escape(displayName);
            string sub = SecurityElement.Escape($"{number} · {simTag} 来电");
            string ansArg = SecurityElement.Escape($"action=answer_call&slot={slotId}&call_id={callId}");
            string decArg = SecurityElement.Escape($"action=decline_call&slot={slotId}&call_id={callId}");
            string xml = $"""
                <toast scenario="incomingCall" launch="action=open_call">
                  <visual>
                    <binding template="ToastGeneric">
                      <text>{title}</text>
                      <text>{sub}</text>
                    </binding>
                  </visual>
                  <audio src="ms-winsoundevent:Notification.Looping.Call" loop="true" />
                  <actions>
                    <action content="接听" arguments="{ansArg}" activationType="foreground" hint-buttonStyle="Success" />
                    <action content="挂断" arguments="{decArg}" activationType="foreground" hint-buttonStyle="Critical" />
                  </actions>
                </toast>
                """;
            var notif = new AppNotification(xml)
            {
                Tag = $"call_{slotId}_{callId}",
                Group = "call",
                Priority = AppNotificationPriority.High,
            };
            AppNotificationManager.Default.Show(notif);
        }
        catch { }
    }
    public void ClearIncomingCallToast(int slotId, int callId)
    {
        if (!_registered) return;
        try { _ = AppNotificationManager.Default.RemoveByTagAndGroupAsync($"call_{slotId}_{callId}", "call"); } catch { }
    }
    private static Dictionary<string, string> ParseArgs(string? raw)
    {
        var dict = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (string.IsNullOrWhiteSpace(raw)) return dict;
        foreach (var pair in raw.Split('&', StringSplitOptions.RemoveEmptyEntries))
        {
            int eq = pair.IndexOf('=');
            if (eq > 0)
            {
                dict[pair[..eq]] = Uri.UnescapeDataString(pair[(eq + 1)..]);
            }
        }
        return dict;
    }
    public void Dispose()
    {
        if (_registered)
        {
            try
            {
                AppNotificationManager.Default.NotificationInvoked -= OnNotificationInvoked;
                AppNotificationManager.Default.Unregister();
            }
            catch { }
            _registered = false;
        }
    }
}
