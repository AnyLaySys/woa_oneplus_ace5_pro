using System.Text.Json;
using System.Text.Json.Serialization;
using Microsoft.UI.Xaml;
namespace Modem.App.Services;
[JsonSerializable(typeof(AppSettings))]
internal partial class SettingsJson : JsonSerializerContext { }

internal sealed class AppSettings
{
    public ElementTheme Theme { get; set; }
    public bool AutoRecordCalls { get; set; }
    public bool DialKeyTones { get; set; }
    public static AppSettings Load(string path)
    {
        try
        {
            var settings = JsonSerializer.Deserialize(File.ReadAllText(path), SettingsJson.Default.AppSettings);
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
            File.WriteAllText(temporary, JsonSerializer.Serialize(this, SettingsJson.Default.AppSettings));
            File.Move(temporary, path, overwrite: true);
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
        }
    }
}
