using PhoneNumbers;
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
