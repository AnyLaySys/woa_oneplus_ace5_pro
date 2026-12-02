using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Media;
namespace Modem.App;
public static class SearchHighlight
{
    public static readonly DependencyProperty QueryProperty = DependencyProperty.RegisterAttached(
        "Query", typeof(string), typeof(SearchHighlight), new PropertyMetadata("", OnQueryChanged));
    private static readonly DependencyProperty ObservedProperty = DependencyProperty.RegisterAttached(
        "Observed", typeof(bool), typeof(SearchHighlight), new PropertyMetadata(false));
    public static string GetQuery(DependencyObject target) => (string)target.GetValue(QueryProperty);
    public static void SetQuery(DependencyObject target, string value) => target.SetValue(QueryProperty, value);
    private static void OnQueryChanged(DependencyObject target, DependencyPropertyChangedEventArgs e)
    {
        if (target is not TextBlock text) return;
        if (!(bool)text.GetValue(ObservedProperty))
        {
            text.SetValue(ObservedProperty, true);
            text.RegisterPropertyChangedCallback(TextBlock.TextProperty, (_, _) => Apply(text, GetQuery(text)));
        }
        Apply(text, (string)e.NewValue);
    }
    internal static void Apply(TextBlock text, string query)
    {
        text.TextHighlighters.Clear();
        if (string.IsNullOrWhiteSpace(query)) return;
        var highlight = new TextHighlighter
        {
            Background = new SolidColorBrush(Colors.Transparent),
            Foreground = (Brush)Application.Current.Resources["AccentFillColorDefaultBrush"],
        };
        foreach (string term in query.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries).Distinct(StringComparer.OrdinalIgnoreCase))
        {
            int offset = 0;
            while (offset < text.Text.Length && text.Text.IndexOf(term, offset, StringComparison.OrdinalIgnoreCase) is int start && start >= 0)
            {
                highlight.Ranges.Add(new TextRange { StartIndex = start, Length = term.Length });
                offset = start + term.Length;
            }
        }
        if (highlight.Ranges.Count > 0) text.TextHighlighters.Add(highlight);
    }
    internal static string Preview(string body, string query)
    {
        string preview = body.Replace('\r', ' ').Replace('\n', ' ');
        int start = string.IsNullOrWhiteSpace(query) ? -1 : preview.IndexOf(query.Trim(), StringComparison.OrdinalIgnoreCase);
        return start > 18 ? "…" + preview[(start - 12)..] : preview;
    }
}
