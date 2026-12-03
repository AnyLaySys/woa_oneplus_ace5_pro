using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media.Animation;
using Modem.Core.Sms;
using Windows.Foundation;
using Windows.System;
namespace Modem.App;
public sealed partial class MainWindow
{
    private FrameworkElement CreateCarrierMessage(MessageItem item, SmsCarrierCard card)
    {
        var message = item.Message;
        var detailStyle = (Style)RootGrid.Resources["CarrierDetailStyle"];
        var title = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        title.Children.Add(new FontIcon
        {
            Glyph = "\xE8C7", FontSize = 16, Style = (Style)RootGrid.Resources["CarrierIconStyle"]
        });
        title.Children.Add(new TextBlock { Text = card.Title, Style = (Style)RootGrid.Resources["RecordTitleStyle"] });
        var highlight = new StackPanel { Spacing = 2 };
        highlight.Children.Add(new TextBlock { Text = card.HighlightLabel, FontSize = 14, Style = detailStyle });
        highlight.Children.Add(new TextBlock
        {
            Text = card.Highlight, FontSize = 30, FontWeight = FontWeights.SemiBold, TextWrapping = TextWrapping.Wrap
        });
        var summary = new StackPanel { Spacing = 14 };
        summary.Children.Add(title);
        summary.Children.Add(highlight);
        if (card.Details.Count > 0) summary.Children.Add(CreateCarrierDetails(card.Details, detailStyle));
        if (card.ActionUri is { } uri)
        {
            var action = CreateMessageCardAction(card.ActionLabel);
            action.Click += async (_, _) => await Launcher.LaunchUriAsync(uri);
            summary.Children.Add(action);
        }
        FrameworkElement? original = item.ShowOriginal ? CreateMessageBody(message, item.Query) : null;
        var body = new Border { Child = item.ShowOriginal ? original : summary };
        var toggle = new HyperlinkButton
        {
            Content = item.ShowOriginal ? "卡片" : "原文",
            HorizontalAlignment = HorizontalAlignment.Left,
            Padding = new Thickness(0, 4, 0, 4),
        };
        toggle.Click += (_, _) =>
        {
            bool showOriginal = body.Child == summary;
            item.ShowOriginal = showOriginal;
            if (showOriginal) original ??= CreateMessageBody(message, item.Query);
            SwitchCardContent(body, showOriginal ? original! : summary);
            toggle.Content = showOriginal ? "卡片" : "原文";
        };
        var panel = new StackPanel { Spacing = 6 };
        panel.Children.Add(body);
        panel.Children.Add(toggle);
        panel.Children.Add(CreateMessageFooter(message));
        return CreateMessageSurface(message, panel, card: true, item.Query);
    }
    private static Button CreateMessageCardAction(string label) => new()
    {
        Content = label,
        MinHeight = 36,
        HorizontalAlignment = HorizontalAlignment.Stretch,
        HorizontalContentAlignment = HorizontalAlignment.Center,
        Style = (Style)Application.Current.Resources["AccentButtonStyle"]
    };
    private void SwitchCardContent(Border bubble, FrameworkElement content)
    {
        double current = bubble.ActualHeight;
        StopElementAnimation(bubble);
        bubble.Child = content;
        if (!_uiSettings.AnimationsEnabled || current == 0) return;
        var padding = bubble.Padding;
        var border = bubble.BorderThickness;
        double width = Math.Max(0, bubble.ActualWidth - padding.Left - padding.Right - border.Left - border.Right);
        content.Measure(new Size(width, double.PositiveInfinity));
        double height = content.DesiredSize.Height + padding.Top + padding.Bottom + border.Top + border.Bottom;
        var animation = new Storyboard();
        AddMotion(animation, bubble, nameof(FrameworkElement.Height), current, height, 210, layout: true);
        PlayElementAnimation(bubble, animation, () => bubble.Height = double.NaN);
        AnimateEntrance(content, y: 4);
    }
    private static Grid CreateCarrierDetails(IReadOnlyList<SmsCarrierCard.Detail> details, Style detailStyle)
    {
        var grid = new Grid { RowSpacing = 8, ColumnSpacing = 14 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(2, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(3, GridUnitType.Star) });
        foreach (var detail in details)
        {
            int row = grid.RowDefinitions.Count;
            grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var label = new TextBlock { Text = detail.Label, Style = detailStyle, TextWrapping = TextWrapping.Wrap };
            var value = new TextBlock { Text = detail.Value, FontWeight = FontWeights.SemiBold, TextWrapping = TextWrapping.Wrap };
            Grid.SetRow(label, row);
            Grid.SetRow(value, row);
            Grid.SetColumn(value, 1);
            grid.Children.Add(label);
            grid.Children.Add(value);
        }
        return grid;
    }
}
