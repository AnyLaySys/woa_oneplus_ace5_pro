using Microsoft.Data.Sqlite;
namespace Modem.Core.Storage;
public sealed partial class PhoneDatabase
{
    public static string NormalizePeer(string peer)
    {
        string value = peer.Trim();
        return IsPhoneNumber(value) ? NormalizePhoneNumber(value) : $"sender:{value.ToUpperInvariant()}";
    }
    public static bool IsPhoneNumber(string value) =>
        value.Any(char.IsAsciiDigit) &&
        value.All(c => char.IsAsciiDigit(c) || char.IsWhiteSpace(c) || c is '+' or '*' or '#' or '-' or '(' or ')' or '.');
    private void MigrateSmsPeers()
    {
        using var cmd = _conn.CreateCommand();
        cmd.CommandText = "PRAGMA user_version;";
        if ((long)cmd.ExecuteScalar()! >= 1) return;
        using var tx = _conn.BeginTransaction();
        cmd.Transaction = tx;
        cmd.CommandText = "SELECT id, peer_number, norm_peer FROM sms_messages;";
        var changes = new List<(long Id, string Peer)>();
        using (var reader = cmd.ExecuteReader())
        {
            while (reader.Read())
            {
                string peer = NormalizePeer(reader.GetString(1));
                if (peer != reader.GetString(2)) changes.Add((reader.GetInt64(0), peer));
            }
        }
        cmd.CommandText = """
            UPDATE sms_messages SET norm_peer = $peer WHERE id = $id;
            UPDATE sms_receive_groups SET norm_peer = $peer WHERE message_id = $id;
            """;
        var id = cmd.Parameters.Add("$id", SqliteType.Integer);
        var key = cmd.Parameters.Add("$peer", SqliteType.Text);
        foreach (var change in changes)
        {
            id.Value = change.Id;
            key.Value = change.Peer;
            cmd.ExecuteNonQuery();
        }
        cmd.Parameters.Clear();
        cmd.CommandText = "PRAGMA user_version = 1;";
        cmd.ExecuteNonQuery();
        tx.Commit();
    }
    private void MigrateRecordSchema()
    {
        using var cmd = _conn.CreateCommand();
        cmd.CommandText = "PRAGMA user_version;";
        long version = (long)cmd.ExecuteScalar()!;
        if (version >= 3) return;
        using var tx = _conn.BeginTransaction();
        cmd.Transaction = tx;
        cmd.CommandText = version < 2 ? """
            ALTER TABLE sms_messages ADD COLUMN is_blocked INTEGER NOT NULL DEFAULT 0;
            ALTER TABLE call_logs ADD COLUMN is_blocked INTEGER NOT NULL DEFAULT 0;
            CREATE INDEX idx_sms_blocked_peer_time ON sms_messages(is_blocked, norm_peer, created_at);
            CREATE INDEX idx_calls_blocked_time ON call_logs(is_blocked, started_at DESC);
            """ : "";
        cmd.CommandText += "ALTER TABLE call_logs ADD COLUMN is_read INTEGER NOT NULL DEFAULT 0; PRAGMA user_version = 3;";
        cmd.ExecuteNonQuery();
        tx.Commit();
    }
    public void MarkMissedCallsRead()
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "UPDATE call_logs SET is_read = 1 WHERE is_read = 0 AND direction = 'missed' AND is_blocked = 0;";
            cmd.ExecuteNonQuery();
        }
    }
    public void DeleteCallNumberHistory(IEnumerable<long> ids, bool blocked = false) =>
        ApplyToRecords("""
            DELETE FROM call_logs WHERE is_blocked = $blocked AND (id = $key OR norm_number = (
                SELECT NULLIF(norm_number, '') FROM call_logs WHERE id = $key AND is_blocked = $blocked
            ));
            """, ids.Distinct(), blocked);
    public void DeleteContacts(IEnumerable<long> ids) =>
        ApplyToRecords("DELETE FROM contacts WHERE id = $key;", ids.Distinct());
    public void DeleteConversations(IEnumerable<string> peers, bool blocked = false) =>
        ApplyToRecords("""
            DELETE FROM sms_receive_parts WHERE group_id IN (SELECT g.id FROM sms_receive_groups g JOIN sms_messages m ON m.id = g.message_id WHERE g.norm_peer = $key AND m.is_blocked = $blocked);
            DELETE FROM sms_receive_groups WHERE message_id IN (SELECT id FROM sms_messages WHERE norm_peer = $key AND is_blocked = $blocked);
            DELETE FROM sms_messages WHERE norm_peer = $key AND is_blocked = $blocked;
            DELETE FROM conversation_prefs WHERE norm_peer = $key AND NOT EXISTS (SELECT 1 FROM sms_messages WHERE norm_peer = $key);
            """, peers.Select(NormalizePeer).Distinct(), blocked);
    public void SetConversationsPinned(IEnumerable<string> peers, bool pinned) =>
        ApplyToRecords(pinned ? """
            INSERT INTO conversation_prefs(norm_peer, is_pinned) VALUES ($key, 1)
            ON CONFLICT(norm_peer) DO UPDATE SET is_pinned = 1;
            """ : "UPDATE conversation_prefs SET is_pinned = 0 WHERE norm_peer = $key;",
            peers.Select(NormalizePeer).Distinct());
    private void ApplyToRecords<T>(string sql, IEnumerable<T> keys, bool blocked = false)
    {
        lock (_lock)
        {
            using var tx = _conn.BeginTransaction();
            using var cmd = _conn.CreateCommand();
            cmd.Transaction = tx;
            cmd.CommandText = sql;
            cmd.Parameters.AddWithValue("$blocked", blocked);
            var key = cmd.Parameters.AddWithValue("$key", DBNull.Value);
            foreach (var value in keys)
            {
                key.Value = value;
                cmd.ExecuteNonQuery();
            }
            tx.Commit();
        }
    }
    public bool AddContactNumber(long contactId, string number)
    {
        lock (_lock)
        {
            using var tx = _conn.BeginTransaction();
            bool added = InsertContactNumber(tx, contactId, number);
            tx.Commit();
            return added;
        }
    }
    private static bool InsertContactNumber(SqliteTransaction tx, long contactId, string number)
    {
        using var cmd = tx.Connection!.CreateCommand();
        cmd.Transaction = tx;
        cmd.CommandText = """
            INSERT OR IGNORE INTO contact_numbers(contact_id, phone_number, norm_number)
            SELECT id, $number, $norm FROM contacts WHERE id = $id AND norm_number <> $norm;
            """;
        cmd.Parameters.AddWithValue("$id", contactId);
        cmd.Parameters.AddWithValue("$number", number);
        cmd.Parameters.AddWithValue("$norm", NormalizePhoneNumber(number));
        return cmd.ExecuteNonQuery() > 0;
    }
    public static bool IsBlockedPrefix(string peer) => peer.Length > 1 && peer[^1] == '*' && peer[..^1].All(char.IsAsciiDigit);
    private const string BlockingRuleCondition = """
        norm_peer = $key OR (
            substr(norm_peer, -1) = '*' AND length(norm_peer) > 1
            AND substr(norm_peer, 1, length(norm_peer) - 1) NOT GLOB '*[^0-9]*'
            AND $key NOT GLOB '*[^0-9]*'
            AND substr($key, 1, length(norm_peer) - 1) = substr(norm_peer, 1, length(norm_peer) - 1)
        )
        """;
    public List<string> GetBlockingRules(string peer)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT peer_number FROM blocked_peers WHERE " + BlockingRuleCondition + ";";
            cmd.Parameters.AddWithValue("$key", NormalizePeer(peer));
            using var reader = cmd.ExecuteReader();
            var rules = new List<string>();
            while (reader.Read()) rules.Add(reader.GetString(0));
            return rules;
        }
    }
    public bool IsPeerBlocked(string peer)
    {
        if (string.IsNullOrWhiteSpace(peer)) return false;
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT 1 FROM blocked_peers WHERE " + BlockingRuleCondition + " LIMIT 1;";
            cmd.Parameters.AddWithValue("$key", NormalizePeer(peer));
            return cmd.ExecuteScalar() is not null;
        }
    }
    public List<string> GetBlockedPeers()
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT peer_number FROM blocked_peers ORDER BY peer_number COLLATE NOCASE;";
            using var reader = cmd.ExecuteReader();
            var peers = new List<string>();
            while (reader.Read()) peers.Add(reader.GetString(0));
            return peers;
        }
    }
    public void SetPeersBlocked(IEnumerable<string> peers, bool blocked)
    {
        lock (_lock)
        {
            using var tx = _conn.BeginTransaction();
            using var cmd = _conn.CreateCommand();
            cmd.Transaction = tx;
            cmd.CommandText = blocked
                ? "INSERT OR IGNORE INTO blocked_peers(norm_peer, peer_number) VALUES ($key, $peer);"
                : "DELETE FROM blocked_peers WHERE norm_peer = $key;";
            var key = cmd.Parameters.Add("$key", SqliteType.Text);
            var peer = cmd.Parameters.Add("$peer", SqliteType.Text);
            foreach (string number in peers.Where(number => !string.IsNullOrWhiteSpace(number)))
            {
                key.Value = NormalizePeer(number);
                peer.Value = number.Trim();
                cmd.ExecuteNonQuery();
            }
            tx.Commit();
        }
    }
}
