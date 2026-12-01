using System.Text.RegularExpressions;

namespace Modem.Core.Sms;

public static partial class SmsWebLinks
{
    private const string UrlChar = @"[a-z0-9._~:/?#\[\]@!$&'()*+,;=%-]";

    public readonly record struct Link(int Start, int Length, Uri Target);

    [GeneratedRegex(@"https?://" + UrlChar + @"+|(?<![a-z0-9_.@%+/-])(?:www\." + UrlChar +
        @"+|(?:[a-z0-9-]+\.)+(?:com|cn|net|org|gov|edu|io|me|cc|co|hk|tw|link|app|site|online|top|xyz)" +
        @"(?![a-z0-9_@-]|\.[a-z0-9])(?::[0-9]{1,5})?(?:[/?#]" + UrlChar + @"*)?)",
        RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)]
    private static partial Regex Candidates();

    public static IEnumerable<Link> Find(string body)
    {
        foreach (Match match in Candidates().Matches(body))
        {
            string text = TrimPunctuation(match.Value);
            bool explicitScheme = text.StartsWith("http://", StringComparison.OrdinalIgnoreCase) ||
                text.StartsWith("https://", StringComparison.OrdinalIgnoreCase);
            string address = explicitScheme ? text : "https://" + text;
            if (Uri.TryCreate(address, UriKind.Absolute, out var target) && target.Host.Length > 0 &&
                (explicitScheme || target.UserInfo.Length == 0) && target.Scheme is "http" or "https")
                yield return new Link(match.Index, text.Length, target);
        }
    }

    private static string TrimPunctuation(string value)
    {
        var text = value.AsSpan();
        while (!text.IsEmpty)
        {
            char end = text[^1];
            if (".,;:!?'".Contains(end) ||
                (end == ')' && text.Count(')') > text.Count('(')) ||
                (end == ']' && text.Count(']') > text.Count('[')))
                text = text[..^1];
            else
                break;
        }
        return value[..text.Length];
    }
}
