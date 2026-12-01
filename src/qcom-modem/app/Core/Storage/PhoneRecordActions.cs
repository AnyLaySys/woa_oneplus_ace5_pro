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

    public void DeleteCallNumberHistory(IEnumerable<long> ids) =>
        ApplyToRecords("""
            DELETE FROM call_logs WHERE id = $key OR norm_number = (
                SELECT NULLIF(norm_number, '') FROM call_logs WHERE id = $key
            );
            """, ids.Distinct());

    public void DeleteContacts(IEnumerable<long> ids) =>
        ApplyToRecords("DELETE FROM contacts WHERE id = $key;", ids.Distinct());

    public void DeleteConversations(IEnumerable<string> peers) =>
        ApplyToRecords("""
            DELETE FROM sms_receive_parts WHERE group_id IN (SELECT id FROM sms_receive_groups WHERE norm_peer = $key);
            DELETE FROM sms_receive_groups WHERE norm_peer = $key;
            DELETE FROM sms_messages WHERE norm_peer = $key;
            DELETE FROM conversation_prefs WHERE norm_peer = $key;
            """, peers.Select(NormalizePeer).Distinct());

    public void SetConversationsPinned(IEnumerable<string> peers, bool pinned) =>
        ApplyToRecords(pinned ? """
            INSERT INTO conversation_prefs(norm_peer, is_pinned) VALUES ($key, 1)
            ON CONFLICT(norm_peer) DO UPDATE SET is_pinned = 1;
            """ : "UPDATE conversation_prefs SET is_pinned = 0 WHERE norm_peer = $key;",
            peers.Select(NormalizePeer).Distinct());

    private void ApplyToRecords<T>(string sql, IEnumerable<T> keys)
    {
        lock (_lock)
        {
            using var tx = _conn.BeginTransaction();
            using var cmd = _conn.CreateCommand();
            cmd.Transaction = tx;
            cmd.CommandText = sql;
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

    public bool IsPeerBlocked(string peer)
    {
        if (string.IsNullOrWhiteSpace(peer)) return false;
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT 1 FROM blocked_peers WHERE norm_peer = $key;";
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
