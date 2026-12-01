using Microsoft.UI;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Media;
using Modem.Core.Models;
using Modem.Core.Sms;

namespace Modem.App;

public sealed partial class MainWindow
{
    private FrameworkElement CreateMessage(SmsMessageRecord message, string? code)
    {
        bool card = code is not null;
        var panel = new StackPanel { Spacing = card ? 8 : 4 };
        if (code is not null)
        {
            panel.Children.Add(new TextBlock
            {
                Text = "验证码",
                Style = (Style)RootGrid.Resources["RecordDetailStyle"],
            });
            panel.Children.Add(new TextBlock
            {
                Text = code,
                FontSize = 32,
                FontWeight = FontWeights.SemiBold,
                IsTextSelectionEnabled = true,
            });
        }

        panel.Children.Add(CreateMessageBody(message));
        if (code is not null) panel.Children.Add(CreateVerificationCopyButton(code));
        panel.Children.Add(CreateMessageFooter(message));
        return CreateMessageSurface(message, panel, card);
    }

    private FrameworkElement CreateMessageSurface(SmsMessageRecord message, FrameworkElement content, bool card)
    {
        var resources = Application.Current.Resources;
        var bubble = new Border
        {
            Style = (Style)RootGrid.Resources["MessageBubbleStyle"],
            HorizontalAlignment = card ? HorizontalAlignment.Stretch
                : message.IsOutgoing ? HorizontalAlignment.Right : HorizontalAlignment.Left,
            Background = (Brush)resources[message.IsOutgoing
                ? message.SlotId == 1 ? "Sim2BadgeBrush" : "Sim1BadgeBrush"
                : card ? "CardBackgroundFillColorDefaultBrush" : "LayerFillColorDefaultBrush"],
            BorderThickness = new Thickness(message.IsOutgoing ? 0 : 1),
            Child = content,
        };
        if (!card) return bubble;

        var row = new Grid();
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star), MaxWidth = bubble.MaxWidth });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(bubble);
        return row;
    }

    private static TextBlock CreateMessageBody(SmsMessageRecord message)
    {
        var body = new TextBlock
        {
            FontSize = 16,
            TextWrapping = TextWrapping.Wrap,
            IsTextSelectionEnabled = true,
        };
        if (message.IsOutgoing) body.Foreground = new SolidColorBrush(Colors.White);

        int offset = 0;
        foreach (var link in SmsWebLinks.Find(message.Body))
        {
            if (link.Start > offset) body.Inlines.Add(new Run { Text = message.Body[offset..link.Start] });
            offset = link.Start + link.Length;
            var hyperlink = new Hyperlink { NavigateUri = link.Target, FontWeight = FontWeights.SemiBold };
            if (message.IsOutgoing) hyperlink.Foreground = body.Foreground;
            hyperlink.Inlines.Add(new Run { Text = message.Body[link.Start..offset] });
            body.Inlines.Add(hyperlink);
        }
        if (offset == 0) body.Text = message.Body;
        else if (offset < message.Body.Length) body.Inlines.Add(new Run { Text = message.Body[offset..] });
        return body;
    }

    private Grid CreateMessageFooter(SmsMessageRecord message)
    {
        string status = message.DeliveryStatus switch
        {
            "sending" when message.IsOutgoing => " · 发送中",
            "failed" when message.IsOutgoing => " · 发送失败",
            "receiving" when !message.IsOutgoing => $" · 接收中 {message.ReceivedParts}/{message.TotalParts} 段",
            _ => "",
        };
        var footer = new Grid { ColumnSpacing = 8, Margin = new Thickness(0, 2, 0, 0) };
        footer.ColumnDefinitions.Add(new ColumnDefinition());
        footer.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var sim = new TextBlock
        {
            Text = $"SIM {message.SlotId + 1}{status}",
            Style = (Style)RootGrid.Resources["RecordSimStyle"],
            TextWrapping = TextWrapping.Wrap,
        };
        var time = new TextBlock
        {
            Text = RecordTime.Format(message.CreatedAt),
            Style = sim.Style,
        };
        if (message.IsOutgoing) sim.Foreground = time.Foreground = new SolidColorBrush(Colors.White);
        footer.Children.Add(sim);
        Grid.SetColumn(time, 1);
        footer.Children.Add(time);
        return footer;
    }
}
