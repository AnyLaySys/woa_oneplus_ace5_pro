using Modem.Core.Models;

namespace Modem.Core.Storage;

public static class CallHistoryQuery
{
    public static IEnumerable<CallLogEntry> Find(IEnumerable<CallLogEntry> history, string query, Func<string, string> resolveRegion)
    {
        string[] parts = PhoneDatabase.IsPhoneNumber(query) ? [query] :
            query.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
        var terms = parts.Select(part =>
        {
            string number = PhoneDatabase.IsPhoneNumber(part) ? PhoneDatabase.NormalizePhoneNumber(part) : "";
            string local = DialHistorySearch.LocalNumberQuery(number);
            return (Text: part, Number: local, Prefix: number != local || part.TrimStart().StartsWith('+'));
        }).ToArray();
        return history.Where(call => terms.All(term =>
            call.DisplayName.Contains(term.Text, StringComparison.OrdinalIgnoreCase) ||
            call.Number.Contains(term.Text, StringComparison.OrdinalIgnoreCase) ||
            (term.Number.Length > 0
                ? MatchNumber(call.Number, term.Number, term.Prefix)
                : MatchRegion(resolveRegion(call.Number), term.Text))));
    }

    private static bool MatchNumber(string number, string query, bool prefix)
    {
        string normalized = PhoneDatabase.NormalizePhoneNumber(number);
        return prefix ? normalized.StartsWith(query, StringComparison.Ordinal) : normalized.Contains(query, StringComparison.Ordinal);
    }

    private static bool MatchRegion(string region, string query) =>
        region.Contains(query, StringComparison.OrdinalIgnoreCase) ||
        region.Replace("省", "").Replace("市", "").Contains(query, StringComparison.OrdinalIgnoreCase);
}
