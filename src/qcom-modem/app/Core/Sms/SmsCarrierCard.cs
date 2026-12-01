using System.Text.RegularExpressions;

namespace Modem.Core.Sms;

public sealed record SmsCarrierCard(string Title, string HighlightLabel, string Highlight,
    IReadOnlyList<SmsCarrierCard.Detail> Details, string ActionLabel, Uri? ActionUri)
{
    public sealed record Detail(string Label, string Value);

    private const string Amount = @"-?[0-9]+(?:\.[0-9]+)?\s*元";
    private const string Traffic = @"[0-9]+(?:\.[0-9]+)?\s*[KMGT]B";
    private const string Minutes = @"[0-9]+(?:\.[0-9]+)?\s*分钟";
    private const string Date = @"(?:[0-9]{4}年)?[0-9]{1,2}月[0-9]{1,2}[日号]";
    private const string DateTime = Date + @"(?:\s*[0-9]{1,2}(?:[:：][0-9]{2}(?:[:：][0-9]{2})?|[时点](?:[0-9]{1,2}分)?))?";
    private const string Cutoff = @"(?:截至|截止(?:到)?)\s*(?<value>" + DateTime + ")";
    private const string Balance = @"(?:(?:账户|话费|当前)\s*)?余额\s*(?:为|是|[:：])?\s*(?<value>" + Amount + ")";
    private const RegexOptions MatchOptions = RegexOptions.CultureInvariant | RegexOptions.IgnoreCase;

    private static readonly Regex Recharge = Pattern(@"(?:成功\s*(?:为[^，。；\r\n]{0,16}?)?(?:充值|[交缴]费)|(?:充值|[交缴]费)成功(?:\s*[:：,，]?\s*(?:充值|[交缴]费))?)\s*(?:金额)?\s*(?:为|[:：])?\s*(?<value>" + Amount + @")|(?:充值|[交缴]费)\s*(?<value>" + Amount + @")\s*(?:成功|到账)");
    private static readonly Regex LowBalance = Pattern(@"余额\s*(?:已|为|[:：])?\s*(?<value>(?:不足|低于|不到|少于)\s*" + Amount + ")");
    private static readonly Regex ItemizedBill = Pattern(@"(?<period>" + Date + @"\s*[-－—~～至到]\s*" + Date + @")\s*(?:(?:合计|共计)?消费|共消费)\s*(?<value>" + Amount + ")");
    private static readonly Regex BillItem = Pattern(@"(?:^|[\r\n；;]|(?=[-－—]))\s*[-－—]?\s*(?<label>[\u4e00-\u9fff]{1,20}?(?:费用|费))\s*[:：]?\s*(?<value>" + Amount + ")");
    private static readonly Regex Quota = Pattern(@"(?<label>(?:本月)?(?:国内)?(?:通用|定向)?流量|(?:本月)?语音套餐)\s*(?:共(?:有|计)|总计|已使用|已用|剩余)[^。；;\r\n]*");

    public static SmsCarrierCard? Parse(string sender, string body)
    {
        string? domain = CarrierDomain(sender);
        if (domain is null && !body.Contains("话费", StringComparison.Ordinal) &&
            !body.Contains("套餐", StringComparison.Ordinal)) return null;

        if (Read(Recharge, body) is { } recharge)
        {
            var details = new List<Detail>();
            Add(details, "充值时间", Read(body, @"(?:您于|充值时间\s*[:：]?|交费时间\s*[:：]?|缴费时间\s*[:：]?)\s*(?<value>" + DateTime + ")"));
            Add(details, "当前余额", Read(body, Balance));
            return new("充值成功", "充值金额", recharge, details, "查看活动", FindAction(domain, body));
        }

        if (Read(LowBalance, body) is { } lowBalance)
        {
            var details = new List<Detail>();
            Add(details, "截至时间", Read(body, Cutoff));
            Uri? action = body.Contains("充值", StringComparison.Ordinal) ? FindAction(domain, body) : null;
            return new("充值提醒", "账户余额", lowBalance, details, "去充值", action);
        }

        Match bill = ItemizedBill.Match(body);
        if (bill.Success)
        {
            var details = new List<Detail>();
            Add(details, "手机号", Read(body, @"[（(]\s*(?<value>1[3-9][0-9](?:[0-9]{8}|[*＊]{4}[0-9]{4}))\s*[）)]"));
            Add(details, "账单时间", bill.Groups["period"].Value);
            foreach (Match item in BillItem.Matches(body))
                Add(details, item.Groups["label"].Value, item.Groups["value"].Value);
            return new("账单提醒", "共消费", bill.Groups["value"].Value, details, "查看账单", FindAction(domain, body));
        }

        string? balance = Read(body, Balance);
        if (balance is null) return null;

        var usage = new List<Detail>();
        string? spend = Read(body, @"本月\s*(?:消费|支出)\s*(?:合计|共计|为|[:：])?\s*(?<value>" + Amount + ")");
        Add(usage, "截至时间", Read(body, Cutoff));
        Add(usage, "本月消费合计", spend);
        var quotas = Quota.Matches(body);
        foreach (Match quota in quotas)
            AddQuota(usage, quota);
        if (spend is null && quotas.Count == 0 && !body.Contains("话费流量直通车", StringComparison.Ordinal)) return null;
        return new("账单提醒", "话费余额", balance, usage, "查看账单", FindAction(domain, body));
    }

    private static void AddQuota(List<Detail> details, Match quota)
    {
        string label = quota.Groups["label"].Value;
        bool voice = label.EndsWith("语音套餐", StringComparison.Ordinal);
        string unit = voice ? Minutes : Traffic;
        string prefix = voice ? "语音" : label.Replace("本月", "", StringComparison.Ordinal);
        Add(details, prefix + "总量", Read(quota.Value, @"(?:共(?:有|计)|总计)\s*(?<value>" + unit + ")"));
        Add(details, prefix + "已用", Read(quota.Value, @"已(?:使用|用)\s*(?<value>" + unit + ")"));
        Add(details, prefix + "剩余", Read(quota.Value, @"剩余\s*(?<value>" + unit + ")"));
    }

    private static Regex Pattern(string pattern) => new(pattern, MatchOptions);

    private static string? Read(string body, string pattern) => Read(Regex.Match(body, pattern, MatchOptions));

    private static string? Read(Regex pattern, string body) => Read(pattern.Match(body));

    private static string? Read(Match match) => match.Groups["value"] is { Success: true } value ? value.Value : null;

    private static void Add(List<Detail> details, string label, string? value)
    {
        if (!string.IsNullOrEmpty(value)) details.Add(new(label, value));
    }

    private static string? CarrierDomain(string sender) => sender.Trim() switch
    {
        "10086" or "1008611" => "10086.cn",
        "10010" => "10010.com",
        "10000" or "10001" => "189.cn",
        _ => null
    };

    private static Uri? FindAction(string? domain, string body)
    {
        if (domain is null) return null;

        foreach (var link in SmsWebLinks.Find(body))
        {
            Uri uri = link.Target;
            if (!body.AsSpan(link.Start, link.Length).StartsWith("https://", StringComparison.OrdinalIgnoreCase) ||
                uri.UserInfo.Length != 0 || !uri.IsDefaultPort) continue;
            if (uri.IdnHost.Equals(domain, StringComparison.OrdinalIgnoreCase) ||
                uri.IdnHost.EndsWith('.' + domain, StringComparison.OrdinalIgnoreCase)) return uri;
        }
        return null;
    }
}
