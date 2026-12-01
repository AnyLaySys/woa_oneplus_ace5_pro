using Modem.Core.Models;

namespace Modem.Core.Sms;

public sealed record SmsSegmentMetrics(bool IsUcs2, int CharCount, int SegmentCount, int RemainingInSegment);

public static class SmsSegmentHelper
{
    public static bool IsPureGsm7(string text)
    {
        foreach (char c in text)
        {
            if (c is '@' or '$' or '\n' or '\r' or '_') continue;
            if ((c >= 0x20 && c <= 0x23) || (c >= 0x25 && c <= 0x3F) ||
                (c >= 0x41 && c <= 0x5A) || (c >= 0x61 && c <= 0x7A)) continue;
            return false;
        }
        return true;
    }

    public static SmsSegmentMetrics Measure(string text)
    {
        if (string.IsNullOrEmpty(text))
            return new SmsSegmentMetrics(false, 0, 1, 160);

        bool ucs2 = !IsPureGsm7(text);
        int len = text.Length;
        int singleCap = ucs2 ? 70 : 160;
        int multiCap = ucs2 ? 67 : 153;

        if (len <= singleCap)
            return new SmsSegmentMetrics(ucs2, len, 1, singleCap - len);

        int segs = (len + multiCap - 1) / multiCap;
        int rem = segs * multiCap - len;
        return new SmsSegmentMetrics(ucs2, len, segs, rem);
    }
}

public sealed class MultipartSmsAssembler
{
    private readonly Modem.Core.Storage.PhoneDatabase _database;

    public MultipartSmsAssembler(Modem.Core.Storage.PhoneDatabase database) => _database = database;

    public SmsReceiveResult? Add(IncomingSmsEvent ev, string carrier = "") =>
        _database.StoreIncomingSms(ev, carrier);

    public static bool IsMultipart(IncomingSmsEvent ev) =>
        ev.ConcatRef is >= 0 and <= 65535 && ev.ConcatTotal is > 1 and <= 255 &&
        ev.ConcatSeq > 0 && ev.ConcatSeq <= ev.ConcatTotal;

    public static DateTimeOffset GetMessageTime(string timestamp, DateTimeOffset receivedAt)
    {
        if (DateTime.TryParseExact(timestamp, "yy-MM-dd HH:mm:ss",
            System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.None, out var local))
            return new DateTimeOffset(DateTime.SpecifyKind(local, DateTimeKind.Local));
        return DateTimeOffset.TryParse(timestamp, System.Globalization.CultureInfo.InvariantCulture,
            System.Globalization.DateTimeStyles.None, out var parsed) ? parsed : receivedAt;
    }
}

public sealed record SmsReceiveResult(SmsMessageRecord Message, bool ShouldNotify);
