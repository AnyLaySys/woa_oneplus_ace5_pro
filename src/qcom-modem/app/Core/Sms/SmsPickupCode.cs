using System.Text.RegularExpressions;
namespace Modem.Core.Sms;
public static partial class SmsPickupCode
{
    private const string Label = @"(?:取件(?:验证)?码|取货码|提货码|取件号|开柜码|取件密码|取货密码|提货密码|领取码)";
    private const string Token = @"(?<![0-9A-Za-z])(?<code>(?:[0-9]{1,4}-[0-9]{1,4}(?:-[0-9]{1,4})?|[0-9]{4,8}))(?![0-9A-Za-z]|-[0-9])";
    private const string Prefix = @"\s*(?:(?:是|为|分别为|分别是)\s*)?[：:=【\[（(\s]*";
    private const string Units = @"(?!\s*(?:分钟|秒钟|小时|天|年|元|件|号柜))";
    public static IReadOnlyList<string> Find(string body)
    {
        string normalized = string.Concat(body.Select(c => c is >= '０' and <= '９' ? (char)(c - '０' + '0') : c is '－' or '–' or '—' ? '-' : c));
        bool logistics = LogisticsPattern().IsMatch(normalized);
        var codes = new List<string>();
        Add(LabelPattern().Matches(normalized));
        if (logistics) Add(ContextPattern().Matches(normalized));
        return codes;
        void Add(MatchCollection matches)
        {
            foreach (Match match in matches)
                foreach (Capture capture in match.Groups["code"].Captures)
                {
                    string code = capture.Value;
                    int digits = code.Count(char.IsAsciiDigit);
                    if (digits is < 4 or > 10 ||
                        DateOnly.TryParseExact(code, "yyyy-MM-dd", out _) || codes.Contains(code)) continue;
                    codes.Add(code);
                }
        }
    }
    [GeneratedRegex(Label + Prefix + Token + Units + @"(?:\s*[、,，/]\s*" + Token + Units + @")*|" +
        Token + @"[】\]）)\s]*(?:是|为)?\s*(?:您的?|你的?)?\s*" + Label, RegexOptions.CultureInvariant)]
    private static partial Regex LabelPattern();
    [GeneratedRegex(@"(?:快递|速递|包裹|驿站|菜鸟|丰巢|快递柜|柜机|取件|取货)", RegexOptions.CultureInvariant)]
    private static partial Regex LogisticsPattern();
    [GeneratedRegex(@"(?:柜机密码|开柜密码|柜门密码|提取码)" + Prefix + Token + Units + @"|(?:请)?凭\s*" + Token +
        @"[】\]）)\s]*(?:到[^，。；\r\n]{0,20})?(?:取件|取货|领取|提货|开柜)", RegexOptions.CultureInvariant)]
    private static partial Regex ContextPattern();
}
