using System.Text.Json;
using Microsoft.UI.Xaml;
namespace Modem.App.Services;
internal sealed class AppSettings
{
    public ElementTheme Theme { get; set; }
    public bool AutoRecordCalls { get; set; }
    public bool DialKeyTones { get; set; }
    public static AppSettings Load(string path)
    {
        try
        {
            var settings = JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(path));
            return settings is not null && Enum.IsDefined(settings.Theme) ? settings : new();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            return new();
        }
    }
    public void Save(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        string temporary = path + ".tmp";
        try
        {
            File.WriteAllText(temporary, JsonSerializer.Serialize(this));
            File.Move(temporary, path, overwrite: true);
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
        }
    }
}
