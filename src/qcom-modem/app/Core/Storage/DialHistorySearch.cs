using System.Text;
using Modem.Core.Models;

namespace Modem.Core.Storage;

public sealed class DialHistorySearch
{
    private static readonly string[] Letters = ["ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ"];
    private readonly Entry[] _entries;

    public DialHistorySearch(IEnumerable<CallLogEntry> history, Func<char, char>? chineseInitial = null)
    {
        _entries = history.Select(call => new Entry(call, PhoneDatabase.NormalizePhoneNumber(call.Number),
            call.DisplayName == call.Number ? "" : NameDigits(call.DisplayName, chineseInitial))).ToArray();
    }

    public static string LettersFor(char digit) => digit is >= '2' and <= '9' ? Letters[digit - '2'] : "";

    public IEnumerable<CallLogEntry> Find(string input)
    {
        string query = PhoneDatabase.NormalizePhoneNumber(input);
        if (query.Length == 0) return [];

        string local = LocalNumberQuery(query);

        return _entries.Select(entry => (entry.Call, Rank: Rank(entry, query, local)))
            .Where(match => match.Rank >= 0)
            .OrderBy(match => match.Rank)
            .Select(match => match.Call);
    }

    internal static string LocalNumberQuery(string query) =>
        query.StartsWith("+86", StringComparison.Ordinal) && query.Length > 3 ? query[3..]
            : query.StartsWith("0086", StringComparison.Ordinal) && query.Length > 4 ? query[4..] : query;

    private static int Rank(Entry entry, string query, string local)
    {
        string number = entry.Number;
        if (number.Length == 0) return -1;
        if (number == local) return 0;
        if (number.StartsWith(local, StringComparison.Ordinal) || entry.Call.Number.StartsWith(query, StringComparison.Ordinal)) return 1;
        if (number.Contains(local, StringComparison.Ordinal)) return 2;
        if (entry.NameDigits.Contains(query, StringComparison.Ordinal)) return 3;
        return -1;
    }

    private static string NameDigits(string name, Func<char, char>? chineseInitial)
    {
        var digits = new StringBuilder(name.Length);
        foreach (char character in name.Normalize(NormalizationForm.FormD).ToUpperInvariant())
        {
            char letter = character is >= '\u3400' and <= '\u9FFF' && chineseInitial != null
                ? chineseInitial(character) : character;
            for (int i = 0; i < Letters.Length; i++)
            {
                if (!Letters[i].Contains(letter)) continue;
                digits.Append((char)('2' + i));
                break;
            }
        }
        return digits.ToString();
    }

    private readonly record struct Entry(CallLogEntry Call, string Number, string NameDigits);
}
