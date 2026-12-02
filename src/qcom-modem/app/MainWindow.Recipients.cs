using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Modem.Core.Models;
using Modem.Core.Storage;
namespace Modem.App;
public sealed partial class MainWindow
{
    private static string[] SplitPeerInput(string input) => input.Split([',', '，', ';', '；', '\r', '\n'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
    private IEnumerable<ConversationSummary> GetRecipientOptions(int source, string filter)
    {
        IEnumerable<ConversationSummary> options = source switch
        {
            0 => _ctrl.Db.GetCallLogs(limit: -1, groupByNumber: true).Select(call => new ConversationSummary
            {
                PeerNumber = call.Number, DisplayName = call.DisplayName, ContactId = call.ContactId,
                LastBody = call.Number, LastCarrier = "通话记录"
            }),
            1 => _ctrl.Db.GetConversations().Select(conversation => new ConversationSummary
            {
                PeerNumber = conversation.PeerNumber, DisplayName = conversation.DisplayName, ContactId = conversation.ContactId,
                LastBody = conversation.PeerNumber, LastCarrier = "信息记录"
            }),
            _ => _ctrl.Db.GetContacts().SelectMany(contact => contact.PhoneNumbers.Select(number => new ConversationSummary
            {
                PeerNumber = number, DisplayName = contact.Name, ContactId = contact.Id,
                LastBody = number, LastCarrier = "联系人"
            }))
        };
        string normalizedFilter = PhoneDatabase.IsPhoneNumber(filter) ? PhoneDatabase.NormalizePhoneNumber(filter) : filter;
        return options.Where(option => !string.IsNullOrWhiteSpace(option.PeerNumber) && option.PeerNumber != "未知号码")
            .DistinctBy(option => PhoneDatabase.NormalizePeer(option.PeerNumber))
            .Where(option => option.DisplayName.Contains(filter, StringComparison.OrdinalIgnoreCase) ||
                option.PeerNumber.Contains(filter, StringComparison.OrdinalIgnoreCase) ||
                (PhoneDatabase.IsPhoneNumber(option.PeerNumber) && PhoneDatabase.NormalizePhoneNumber(option.PeerNumber)
                    .Contains(normalizedFilter, StringComparison.OrdinalIgnoreCase)));
    }
    private Button CreateRecordIconButton(Symbol symbol, string label)
    {
        var button = new Button { Content = new SymbolIcon(symbol), Style = (Style)RootGrid.Resources["RecordActionButtonStyle"] };
        AutomationProperties.SetName(button, label);
        ToolTipService.SetToolTip(button, label);
        return button;
    }
    private static Button CreatePeerChip(string number, string label, string action, Action remove)
    {
        var chip = new Button
        {
            Padding = new Thickness(8, 4, 6, 4), CornerRadius = new CornerRadius(14),
            Content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, Children =
            {
                new TextBlock { Text = label, VerticalAlignment = VerticalAlignment.Center },
                new SymbolIcon { Symbol = Symbol.Cancel, Width = 12, Height = 12 }
            }}
        };
        AutomationProperties.SetName(chip, action + " " + label + " " + number);
        ToolTipService.SetToolTip(chip, number);
        chip.Click += (_, _) => remove();
        return chip;
    }
    private static void HighlightText(DependencyObject root, string query)
    {
        if (root is TextBlock text) SearchHighlight.Apply(text, query);
        if (root is Panel panel)
        {
            foreach (var child in panel.Children) HighlightText(child, query);
            return;
        }
        if (root is Border { Child: { } content })
        {
            HighlightText(content, query);
            return;
        }
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++)
            HighlightText(VisualTreeHelper.GetChild(root, i), query);
    }
    private static bool HasSearchHighlight(DependencyObject root)
    {
        if (root is TextBlock text && text.TextHighlighters.Count > 0) return true;
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++)
            if (HasSearchHighlight(VisualTreeHelper.GetChild(root, i))) return true;
        return false;
    }
}
