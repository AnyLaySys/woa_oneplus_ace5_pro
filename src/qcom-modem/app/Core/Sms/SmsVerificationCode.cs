using System.Text.RegularExpressions;

namespace Modem.Core.Sms;

public static partial class SmsVerificationCode
{
    private const string Label = @"(?:验证码|校验码|动态(?:密码|码)|一次性(?:密码|代码)|\b(?:verification\s+code|security\s+code|(?:log[ -]?in|authentication)\s+code|one[- ]time\s+(?:password|passcode|code)|OTP)\b)";
    private const string Code = @"(?<![0-9０-９])(?<code>[0-9０-９]{4,8})(?![0-9０-９])";

    public static string? Find(string body)
    {
        var match = CodePattern().Match(body);
        if (!match.Success) return null;
        return string.Concat(match.Groups["code"].Value.Select(digit => digit >= '０' ? (char)(digit - '０' + '0') : digit));
    }

    [GeneratedRegex(Label + @"\s*(?:是|为|is\b)?[\s:：=【\[（(]*" + Code + @"(?!\s*(?:分钟|秒钟|小时|天|年|元))|" +
        Code + @"[\s:：\[（(]*(?:是|为|is\b|as\b)?\s*(?:您的?|你的?|your\b)?\s*(?:(?:短信|手机|登录|注册|身份验证)\s*){0,3}" + Label,
        RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)]
    private static partial Regex CodePattern();
}
