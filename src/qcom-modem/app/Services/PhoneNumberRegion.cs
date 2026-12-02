using PhoneNumbers;
using Modem.Core.Storage;
using CountryCodeSource = PhoneNumbers.PhoneNumber.Types.CountryCodeSource;
namespace Modem.App.Services;
internal static class PhoneNumberRegion
{
    private const string DefaultRegion = "CN";
    private const int ChinaCallingCode = 86;
    private static readonly PhoneNumberUtil PhoneUtil = PhoneNumberUtil.GetInstance();
    private static readonly PhoneNumberOfflineGeocoder Geocoder = PhoneNumberOfflineGeocoder.GetInstance();
    private static readonly Locale ChineseLocale = new("zh", DefaultRegion);
    private static readonly string ChinaLabel = ChineseLocale.GetDisplayCountry(ChineseLocale.Language);
    public static string Resolve(string value, bool allowPrefix = false)
    {
        if (string.IsNullOrWhiteSpace(value) || value[0] is '*' or '#') return "";
        string service = ResolveServiceNumber(value);
        if (service.Length > 0) return service;
        try
        {
            var number = allowPrefix
                ? PhoneUtil.ParseAndKeepRawInput(value, DefaultRegion)
                : PhoneUtil.Parse(value, DefaultRegion);
            string region = Geocoder.GetDescriptionForNumber(number, ChineseLocale);
            if (number.CountryCode != ChinaCallingCode) return region;
            if (allowPrefix && region.Length == 0)
                region = ResolveMainlandPrefix(number, value);
            return region == ChinaLabel ? "" : region;
        }
        catch (NumberParseException) { return ""; }
    }
    private static string ResolveServiceNumber(string value) => PhoneDatabase.IsPhoneNumber(value)
        ? PhoneDatabase.NormalizePhoneNumber(value) switch
        {
            "110" => "报警电话", "119" => "火警电话", "120" => "急救电话", "122" => "交通事故报警",
            "96110" => "反电信网络诈骗",
            "114" => "号码查询", "12306" => "铁路客户服务", "12315" => "消费者投诉电话",
            "12320" => "公共卫生公益热线", "12328" => "交通运输服务监督", "12329" => "住房公积金热线",
            "12333" => "人力资源社会保障", "12345" => "政务服务便民热线", "12348" => "公共法律服务热线",
            "12358" => "价格举报电话", "12369" => "环保投诉电话", "12388" => "纪检监察机关举报电话",
            "12309" => "检察机关举报电话", "12395" => "水上遇险求救电话",
            "12366" => "纳税服务热线", "12367" => "移民管理服务热线",
            "10000" => "中国电信", "10001" => "中国电信自助服务", "10010" => "中国联通",
            "10086" or "1008611" => "中国移动", "10099" => "中国广电",
            "95533" => "中国建设银行", "95555" => "招商银行", "95559" => "交通银行",
            "95566" => "中国银行", "95580" => "中国邮政储蓄银行", "95588" => "中国工商银行", "95599" => "中国农业银行",
            "11183" => "EMS", "11185" => "中国邮政", "95338" => "顺丰速运",
            _ => ""
        } : "";
    private static string ResolveMainlandPrefix(PhoneNumber number, string value)
    {
        ReadOnlySpan<char> digits = PhoneUtil.GetNationalSignificantNumber(number);
        bool hasTrunkPrefix = digits[0] == '0';
        if (hasTrunkPrefix) digits = digits[1..];
        if (!CanResolveMainlandPrefix(digits, number.CountryCodeSource, value)) return "";
        if (hasTrunkPrefix)
            number = new PhoneNumber.Builder().SetCountryCode(ChinaCallingCode).SetNationalNumber(number.NationalNumber).Build();
        return Geocoder.GetDescriptionForValidNumber(number, ChineseLocale);
    }
    private static bool CanResolveMainlandPrefix(ReadOnlySpan<char> digits, CountryCodeSource source, string value)
    {
        if (digits.Length < 2 || digits[0] == '0') return false;
        if (digits[0] == '1' && digits[1] is >= '3' and <= '9')
            return digits.Length is >= 7 and < 11;
        int areaCodeLength = digits[0] is '1' or '2' ? 2 : 3;
        return digits.Length >= areaCodeLength &&
            (source is CountryCodeSource.FROM_NUMBER_WITH_PLUS_SIGN or CountryCodeSource.FROM_NUMBER_WITH_IDD ||
             PhoneNumberUtil.NormalizeDigitsOnly(value).StartsWith('0'));
    }
}
