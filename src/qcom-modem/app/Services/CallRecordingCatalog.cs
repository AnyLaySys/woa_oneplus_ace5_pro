using System.Globalization;
using Modem.Core.Models;
using Modem.Core.Storage;
namespace Modem.App.Services;
internal static class CallRecordingCatalog
{
    internal static Dictionary<long, List<string>> Match(
        IReadOnlyList<CallLogEntry> calls,
        IReadOnlyList<(string Path, string Number, int Slot, DateTimeOffset StartedAt)> links,
        string directory)
    {
        var result = new Dictionary<long, List<string>>();
        var registered = links.Select(link => link.Path).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var link in links)
        {
            var call = calls.FirstOrDefault(call => call.SlotId == link.Slot && call.StartedAt == link.StartedAt &&
                PhoneDatabase.NormalizePhoneNumber(call.Number) == link.Number);
            if (call is not null && File.Exists(link.Path)) Add(call.Id, link.Path);
        }
        if (!Directory.Exists(directory)) return result;
        try
        {
            foreach (string path in Directory.EnumerateFiles(directory, "*.wav").Order(StringComparer.OrdinalIgnoreCase))
            {
                if (registered.Contains(path)) continue;
                string[] parts = Path.GetFileNameWithoutExtension(path).Split('_');
                if (parts.Length is not (3 or 4) || !PhoneDatabase.IsPhoneNumber(parts[0]) ||
                    (parts.Length == 4 && (!int.TryParse(parts[3], out int suffix) || suffix < 2)) ||
                    !DateTimeOffset.TryParseExact($"{parts[1]}_{parts[2]}", "yyyy-MM-dd_HH-mm-ss",
                        CultureInfo.InvariantCulture, DateTimeStyles.AssumeLocal, out var recordedAt)) continue;
                string number = PhoneDatabase.NormalizePhoneNumber(parts[0]);
                var matches = calls.Where(call => call.DurationSeconds > 0 &&
                    PhoneDatabase.NormalizePhoneNumber(call.Number) == number &&
                    recordedAt >= call.StartedAt.AddSeconds(-1) &&
                    recordedAt <= call.StartedAt.AddSeconds(call.DurationSeconds + 30)).Take(2).ToArray();
                if (matches.Length == 1) Add(matches[0].Id, path);
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        return result;
        void Add(long id, string path)
        {
            if (!result.TryGetValue(id, out var files)) result[id] = files = [];
            files.Add(path);
        }
    }
}
