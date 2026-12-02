namespace Modem.Core.Storage;
public sealed partial class PhoneDatabase
{
    public void AddCallRecording(string number, int slot, DateTimeOffset startedAt, string path)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "INSERT OR REPLACE INTO call_recordings (path, norm_number, slot_id, call_started_at) VALUES ($path, $number, $slot, $time);";
            cmd.Parameters.AddWithValue("$path", path);
            cmd.Parameters.AddWithValue("$number", NormalizePhoneNumber(number));
            cmd.Parameters.AddWithValue("$slot", slot);
            cmd.Parameters.AddWithValue("$time", startedAt.ToString("O"));
            cmd.ExecuteNonQuery();
        }
    }
    public List<(string Path, string Number, int Slot, DateTimeOffset StartedAt)> GetCallRecordings(string number)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT path, norm_number, slot_id, call_started_at FROM call_recordings WHERE norm_number = $number;";
            cmd.Parameters.AddWithValue("$number", NormalizePhoneNumber(number));
            using var reader = cmd.ExecuteReader();
            var recordings = new List<(string, string, int, DateTimeOffset)>();
            while (reader.Read())
                recordings.Add((reader.GetString(0), reader.GetString(1), reader.GetInt32(2), DateTimeOffset.Parse(reader.GetString(3))));
            return recordings;
        }
    }
}
