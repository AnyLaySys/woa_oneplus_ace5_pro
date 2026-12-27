using Modem.Core.Models;
using Microsoft.Data.Sqlite;
namespace Modem.Core.Storage;
public sealed partial class PhoneDatabase : IDisposable
{
    private readonly SqliteConnection _conn;
    private readonly object _lock = new();
    public string DbPath { get; }
    public PhoneDatabase(string dbPath)
    {
        DbPath = dbPath;
        var dir = Path.GetDirectoryName(dbPath);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        _conn = new SqliteConnection($"Data Source={dbPath};Cache=Shared;Foreign Keys=True");
        _conn.Open();
        InitSchema();
        MigrateSmsPeers();
        MigrateRecordSchema();
        PrepareSmsInbox();
    }
    public static string NormalizePhoneNumber(string raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return "";
        var chars = raw.Where(c => (c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#').ToArray();
        var s = new string(chars);
        if (s.StartsWith("+86") && s.Length >= 13) return s[3..];
        if (s.StartsWith("0086") && s.Length >= 14) return s[4..];
        return s;
    }
    private void InitSchema()
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                PRAGMA journal_mode=WAL;
                PRAGMA synchronous=NORMAL;
                CREATE TABLE IF NOT EXISTS contacts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    name TEXT NOT NULL,
                    phone_number TEXT NOT NULL,
                    norm_number TEXT NOT NULL,
                    preferred_slot INTEGER NOT NULL DEFAULT -1,
                    notes TEXT NOT NULL DEFAULT ''
                );
                CREATE INDEX IF NOT EXISTS idx_contacts_norm ON contacts(norm_number);
                CREATE TABLE IF NOT EXISTS contact_numbers (
                    id INTEGER PRIMARY KEY,
                    contact_id INTEGER NOT NULL REFERENCES contacts(id) ON DELETE CASCADE,
                    phone_number TEXT NOT NULL,
                    norm_number TEXT NOT NULL,
                    UNIQUE (contact_id, norm_number)
                );
                CREATE INDEX IF NOT EXISTS idx_additional_numbers_norm ON contact_numbers(norm_number);
                CREATE VIEW IF NOT EXISTS contact_phone_numbers AS
                    SELECT id AS contact_id, norm_number FROM contacts
                    UNION ALL SELECT contact_id, norm_number FROM contact_numbers;
                CREATE TABLE IF NOT EXISTS contact_avatars (
                    contact_id INTEGER PRIMARY KEY REFERENCES contacts(id) ON DELETE CASCADE,
                    image BLOB NOT NULL
                );
                CREATE TABLE IF NOT EXISTS peer_avatars (
                    norm_peer TEXT PRIMARY KEY,
                    image BLOB NOT NULL
                );
                CREATE TABLE IF NOT EXISTS blocked_peers (
                    norm_peer TEXT PRIMARY KEY,
                    peer_number TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS sms_messages (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    peer_number TEXT NOT NULL,
                    norm_peer TEXT NOT NULL,
                    slot_id INTEGER NOT NULL DEFAULT 0,
                    iccid TEXT NOT NULL DEFAULT '',
                    carrier TEXT NOT NULL DEFAULT '',
                    is_outgoing INTEGER NOT NULL DEFAULT 0,
                    body TEXT NOT NULL,
                    created_at TEXT NOT NULL,
                    is_read INTEGER NOT NULL DEFAULT 0,
                    delivery_status TEXT NOT NULL DEFAULT 'sent'
                );
                CREATE INDEX IF NOT EXISTS idx_sms_norm_time ON sms_messages(norm_peer, created_at);
                CREATE TABLE IF NOT EXISTS sms_receive_groups (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    message_id INTEGER NOT NULL UNIQUE,
                    norm_peer TEXT NOT NULL,
                    slot_id INTEGER NOT NULL,
                    iccid TEXT NOT NULL,
                    concat_ref INTEGER NOT NULL,
                    total INTEGER NOT NULL,
                    sent_at INTEGER NOT NULL,
                    source_time TEXT NOT NULL
                );
                CREATE INDEX IF NOT EXISTS idx_sms_receive_group
                    ON sms_receive_groups(norm_peer, slot_id, iccid, concat_ref, total, sent_at);
                CREATE TABLE IF NOT EXISTS sms_receive_parts (
                    group_id INTEGER NOT NULL,
                    seq INTEGER NOT NULL,
                    body TEXT NOT NULL,
                    PRIMARY KEY (group_id, seq)
                );
                CREATE TABLE IF NOT EXISTS conversation_prefs (
                    norm_peer TEXT PRIMARY KEY,
                    is_pinned INTEGER NOT NULL DEFAULT 0,
                    preferred_slot INTEGER NOT NULL DEFAULT -1
                );
                CREATE TABLE IF NOT EXISTS call_logs (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    number TEXT NOT NULL,
                    norm_number TEXT NOT NULL,
                    slot_id INTEGER NOT NULL DEFAULT 0,
                    iccid TEXT NOT NULL DEFAULT '',
                    carrier TEXT NOT NULL DEFAULT '',
                    direction TEXT NOT NULL,
                    mode TEXT NOT NULL DEFAULT 'Voice',
                    started_at TEXT NOT NULL,
                    duration_sec INTEGER NOT NULL DEFAULT 0
                );
                CREATE TABLE IF NOT EXISTS call_recordings (
                    path TEXT PRIMARY KEY,
                    norm_number TEXT NOT NULL,
                    slot_id INTEGER NOT NULL,
                    call_started_at TEXT NOT NULL
                );
                CREATE INDEX IF NOT EXISTS idx_recordings_call ON call_recordings(norm_number, slot_id, call_started_at);
                CREATE INDEX IF NOT EXISTS idx_calls_time ON call_logs(started_at DESC);
                CREATE INDEX IF NOT EXISTS idx_calls_norm_id ON call_logs(norm_number, id DESC);
                """;
            cmd.ExecuteNonQuery();
        }
    }
    public long AddSms(SmsMessageRecord msg)
    {
        var norm = NormalizePeer(msg.PeerNumber);
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                INSERT INTO sms_messages (peer_number, norm_peer, slot_id, iccid, carrier, is_outgoing, body, created_at, is_read, delivery_status, is_blocked)
                VALUES ($peer, $norm, $slot, $iccid, $carrier, $out, $body, $ts, $read, $st, $blocked);
                SELECT last_insert_rowid();
                """;
            cmd.Parameters.AddWithValue("$peer", msg.PeerNumber);
            cmd.Parameters.AddWithValue("$norm", norm);
            cmd.Parameters.AddWithValue("$slot", msg.SlotId);
            cmd.Parameters.AddWithValue("$iccid", msg.Iccid);
            cmd.Parameters.AddWithValue("$carrier", msg.Carrier);
            cmd.Parameters.AddWithValue("$out", msg.IsOutgoing ? 1 : 0);
            cmd.Parameters.AddWithValue("$blocked", msg.IsBlocked);
            cmd.Parameters.AddWithValue("$body", msg.Body);
            cmd.Parameters.AddWithValue("$ts", msg.CreatedAt.ToString("O"));
            cmd.Parameters.AddWithValue("$read", msg.IsRead ? 1 : 0);
            cmd.Parameters.AddWithValue("$st", msg.DeliveryStatus);
            msg.Id = (long)(cmd.ExecuteScalar() ?? 0L);
            return msg.Id;
        }
    }
    public void UpdateSmsStatus(long id, string status)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "UPDATE sms_messages SET delivery_status = $st WHERE id = $id;";
            cmd.Parameters.AddWithValue("$st", status);
            cmd.Parameters.AddWithValue("$id", id);
            cmd.ExecuteNonQuery();
        }
    }
    public void MarkConversationRead(string peerNumber, bool blocked = false)
    {
        var norm = NormalizePeer(peerNumber);
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "UPDATE sms_messages SET is_read = 1 WHERE delivery_status <> 'receiving' AND norm_peer = $norm AND is_read = 0 AND is_blocked = $blocked;";
            cmd.Parameters.AddWithValue("$norm", norm);
            cmd.Parameters.AddWithValue("$blocked", blocked);
            cmd.ExecuteNonQuery();
        }
    }
    public int GetUnreadCount(bool calls = false)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = calls
                ? "SELECT COUNT(*) FROM call_logs WHERE is_read = 0 AND direction = 'missed' AND is_blocked = 0;"
                : "SELECT COUNT(*) FROM sms_inbox WHERE is_read = 0 AND is_outgoing = 0 AND is_blocked = 0;";
            return Convert.ToInt32(cmd.ExecuteScalar());
        }
    }
    public ConversationSummary? GetConversation(string peer, bool blocked = false) => GetConversations(null, NormalizePeer(peer), blocked).SingleOrDefault();
    public List<ConversationSummary> GetConversations(string? filter = null, bool blocked = false) => GetConversations(filter, null, blocked);
    private List<ConversationSummary> GetConversations(string? filter, string? normalizedPeer, bool blocked)
    {
        filter = filter?.Trim();
        var list = new List<ConversationSummary>();
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                SELECT m.peer_number,
                       m.norm_peer,
                       COALESCE((SELECT hit.body FROM sms_inbox hit WHERE hit.norm_peer = m.norm_peer AND hit.is_blocked = $blocked
                                 AND $filter IS NOT NULL AND instr(lower(hit.body), lower($filter)) > 0
                                 ORDER BY julianday(hit.created_at) DESC, hit.id DESC LIMIT 1), m.body),
                       m.created_at,
                       m.slot_id,
                       m.carrier,
                       COALESCE((SELECT COUNT(*) FROM sms_inbox u WHERE u.norm_peer = m.norm_peer AND u.is_read = 0 AND u.is_outgoing = 0 AND u.is_blocked = $blocked), 0) AS unread,
                       COALESCE((SELECT p.is_pinned FROM conversation_prefs p WHERE p.norm_peer = m.norm_peer), 0) AS pinned,
                       COALESCE(c.name, '') AS cname, COALESCE(c.id, 0)
                FROM sms_inbox m
                LEFT JOIN contacts c ON c.id = (SELECT MIN(n.contact_id) FROM contact_phone_numbers n
                                                WHERE n.norm_number = m.norm_peer)
                WHERE m.is_blocked = $blocked AND ($peer IS NULL OR m.norm_peer = $peer)
                  AND m.id = (SELECT latest.id FROM sms_inbox latest WHERE latest.norm_peer = m.norm_peer AND latest.is_blocked = $blocked
                              ORDER BY julianday(latest.created_at) DESC, latest.id DESC LIMIT 1)
                ORDER BY pinned DESC, julianday(m.created_at) DESC, m.id DESC;
                """;
            cmd.Parameters.AddWithValue("$peer", (object?)normalizedPeer ?? DBNull.Value);
            cmd.Parameters.AddWithValue("$blocked", blocked);
            cmd.Parameters.AddWithValue("$filter", string.IsNullOrWhiteSpace(filter) ? DBNull.Value : filter.Trim());
            using var r = cmd.ExecuteReader();
            while (r.Read())
            {
                var peer = r.GetString(0);
                var body = r.GetString(2);
                var cname = r.GetString(8);
                if (!string.IsNullOrWhiteSpace(filter))
                {
                    if (!peer.Contains(filter, StringComparison.OrdinalIgnoreCase) &&
                        !cname.Contains(filter, StringComparison.OrdinalIgnoreCase) &&
                        !body.Contains(filter, StringComparison.OrdinalIgnoreCase))
                        continue;
                }
                list.Add(new ConversationSummary
                {
                    PeerNumber = peer,
                    DisplayName = string.IsNullOrEmpty(cname) ? peer : cname,
                    ContactId = r.GetInt64(9),
                    LastBody = body,
                    LastTime = DateTimeOffset.TryParse(r.GetString(3), out var dt) ? dt : DateTimeOffset.Now,
                    LastSlotId = r.GetInt32(4),
                    LastCarrier = r.GetString(5),
                    UnreadCount = r.GetInt32(6),
                    IsPinned = r.GetInt32(7) != 0,
                });
            }
        }
        return list;
    }
    public List<SmsMessageRecord> GetMessages(string peerNumber, int limit = 200, bool blocked = false)
    {
        var norm = NormalizePeer(peerNumber);
        var list = new List<SmsMessageRecord>();
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                SELECT m.id, m.peer_number, m.slot_id, m.iccid, m.carrier, m.is_outgoing, m.body,
                       m.created_at, m.is_read, m.delivery_status,
                       COALESCE(g.total, 1),
                       COALESCE((SELECT COUNT(*) FROM sms_receive_parts p WHERE p.group_id = g.id), 1), m.is_blocked
                FROM (SELECT * FROM sms_inbox WHERE norm_peer = $norm AND is_blocked = $blocked
                      ORDER BY julianday(created_at) DESC, id DESC LIMIT $lim) m
                LEFT JOIN sms_receive_groups g ON g.message_id = m.id
                ORDER BY julianday(m.created_at) ASC, m.id ASC;
                """;
            cmd.Parameters.AddWithValue("$norm", norm);
            cmd.Parameters.AddWithValue("$lim", limit);
            cmd.Parameters.AddWithValue("$blocked", blocked);
            using var r = cmd.ExecuteReader();
            while (r.Read())
            {
                list.Add(new SmsMessageRecord
                {
                    Id = r.GetInt64(0),
                    PeerNumber = r.GetString(1),
                    SlotId = r.GetInt32(2),
                    Iccid = r.GetString(3),
                    Carrier = r.GetString(4),
                    IsOutgoing = r.GetInt32(5) != 0,
                    Body = r.GetString(6),
                    CreatedAt = DateTimeOffset.TryParse(r.GetString(7), out var dt) ? dt : DateTimeOffset.Now,
                    IsRead = r.GetInt32(8) != 0,
                    DeliveryStatus = r.GetString(9),
                    TotalParts = r.GetInt32(10),
                    ReceivedParts = r.GetInt32(11),
                    IsBlocked = r.GetInt32(12) != 0,
                });
            }
        }
        return list;
    }
    public long AddCallLog(CallLogEntry entry)
    {
        var norm = NormalizePhoneNumber(entry.Number);
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                INSERT INTO call_logs (number, norm_number, slot_id, iccid, carrier, direction, mode, started_at, duration_sec, is_blocked, is_read)
                VALUES ($num, $norm, $slot, $iccid, $carrier, $dir, $mode, $ts, $dur, $blocked, $read);
                SELECT last_insert_rowid();
                """;
            cmd.Parameters.AddWithValue("$num", entry.Number);
            cmd.Parameters.AddWithValue("$norm", norm);
            cmd.Parameters.AddWithValue("$slot", entry.SlotId);
            cmd.Parameters.AddWithValue("$iccid", entry.Iccid);
            cmd.Parameters.AddWithValue("$carrier", entry.Carrier);
            cmd.Parameters.AddWithValue("$dir", entry.Direction);
            cmd.Parameters.AddWithValue("$mode", entry.Mode);
            cmd.Parameters.AddWithValue("$ts", entry.StartedAt.ToString("O"));
            cmd.Parameters.AddWithValue("$dur", entry.DurationSeconds);
            cmd.Parameters.AddWithValue("$blocked", entry.IsBlocked);
            cmd.Parameters.AddWithValue("$read", entry.Direction != "missed" || entry.IsBlocked);
            entry.Id = (long)(cmd.ExecuteScalar() ?? 0L);
            return entry.Id;
        }
    }
    public List<CallLogEntry> GetCallLogs(int limit = 150, bool dialedOnly = false, bool groupByNumber = false, string? number = null, bool blocked = false)
    {
        var list = new List<CallLogEntry>();
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                SELECT l.id, l.number, l.slot_id, l.iccid, l.carrier, l.direction, l.mode, l.started_at, l.duration_sec,
                       COALESCE(c.name, '') AS cname, COALESCE(c.id, 0), l.is_blocked
                FROM call_logs l
                LEFT JOIN contacts c ON c.id = (SELECT MIN(n.contact_id) FROM contact_phone_numbers n
                                                WHERE n.norm_number = NULLIF(l.norm_number, ''))
                WHERE l.is_blocked = $blocked AND ($peer IS NULL OR l.norm_number = $peer) AND ($grouped = 0 OR l.id IN (
                    SELECT id FROM (
                        SELECT id, ROW_NUMBER() OVER (
                            PARTITION BY norm_number, CASE WHEN norm_number = '' THEN id END
                            ORDER BY julianday(started_at) DESC, id DESC
                        ) AS position
                        FROM call_logs WHERE is_blocked = $blocked AND ($dialedOnly = 0 OR direction = 'outgoing')
                    ) WHERE position = 1
                ))
                ORDER BY julianday(l.started_at) DESC, l.id DESC
                LIMIT $lim;
                """;
            cmd.Parameters.AddWithValue("$lim", limit);
            cmd.Parameters.AddWithValue("$dialedOnly", dialedOnly);
            cmd.Parameters.AddWithValue("$blocked", blocked);
            cmd.Parameters.AddWithValue("$grouped", groupByNumber || dialedOnly);
            cmd.Parameters.AddWithValue("$peer", number is null ? DBNull.Value : NormalizePhoneNumber(number));
            using var r = cmd.ExecuteReader();
            while (r.Read())
            {
                var num = r.GetString(1);
                var cname = r.GetString(9);
                list.Add(new CallLogEntry
                {
                    Id = r.GetInt64(0),
                    Number = num,
                    DisplayName = string.IsNullOrEmpty(cname) ? num : cname,
                    ContactId = r.GetInt64(10),
                    SlotId = r.GetInt32(2),
                    Iccid = r.GetString(3),
                    Carrier = r.GetString(4),
                    Direction = r.GetString(5),
                    Mode = r.GetString(6),
                    StartedAt = DateTimeOffset.TryParse(r.GetString(7), out var dt) ? dt : DateTimeOffset.Now,
                    DurationSeconds = r.GetInt32(8),
                    IsBlocked = r.GetInt32(11) != 0,
                });
            }
        }
        return list;
    }
    public long UpsertContact(ContactEntry c)
    {
        var norm = NormalizePhoneNumber(c.PhoneNumber);
        lock (_lock)
        {
            using var tx = _conn.BeginTransaction();
            using var cmd = _conn.CreateCommand();
            cmd.Transaction = tx;
            if (c.Id > 0)
            {
                cmd.CommandText = """
                    UPDATE contacts SET name=$name, phone_number=$num, norm_number=$norm, preferred_slot=$slot, notes=$notes
                    WHERE id=$id;
                    """;
                cmd.Parameters.AddWithValue("$id", c.Id);
            }
            else
            {
                cmd.CommandText = """
                    INSERT INTO contacts (name, phone_number, norm_number, preferred_slot, notes)
                    VALUES ($name, $num, $norm, $slot, $notes);
                    SELECT last_insert_rowid();
                    """;
            }
            cmd.Parameters.AddWithValue("$name", c.Name);
            cmd.Parameters.AddWithValue("$num", c.PhoneNumber);
            cmd.Parameters.AddWithValue("$norm", norm);
            cmd.Parameters.AddWithValue("$slot", c.PreferredSlot);
            cmd.Parameters.AddWithValue("$notes", c.Notes);
            if (c.Id > 0) cmd.ExecuteNonQuery();
            else c.Id = (long)(cmd.ExecuteScalar() ?? 0L);
            cmd.Parameters.Clear();
            cmd.CommandText = "DELETE FROM contact_numbers WHERE contact_id = $id;";
            cmd.Parameters.AddWithValue("$id", c.Id);
            cmd.ExecuteNonQuery();
            foreach (string number in c.AdditionalNumbers) InsertContactNumber(tx, c.Id, number);
            tx.Commit();
            return c.Id;
        }
    }
    public List<ContactEntry> GetContacts(string? filter = null)
    {
        var list = new List<ContactEntry>();
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT contact_id, phone_number FROM contact_numbers ORDER BY id;";
            var numbers = new Dictionary<long, List<string>>();
            using (var additional = cmd.ExecuteReader())
            {
                while (additional.Read())
                {
                    long id = additional.GetInt64(0);
                    if (!numbers.TryGetValue(id, out var phones)) numbers[id] = phones = [];
                    phones.Add(additional.GetString(1));
                }
            }
            cmd.CommandText = "SELECT id, name, phone_number, preferred_slot, notes FROM contacts ORDER BY name COLLATE NOCASE ASC;";
            using var r = cmd.ExecuteReader();
            while (r.Read())
            {
                var name = r.GetString(1);
                var num = r.GetString(2);
                long id = r.GetInt64(0);
                IReadOnlyList<string> phones = numbers.GetValueOrDefault(id) ?? [];
                if (!string.IsNullOrWhiteSpace(filter) &&
                    !name.Contains(filter, StringComparison.OrdinalIgnoreCase) &&
                    !num.Contains(filter, StringComparison.OrdinalIgnoreCase) &&
                    !phones.Any(phone => phone.Contains(filter, StringComparison.OrdinalIgnoreCase)))
                    continue;
                list.Add(new ContactEntry
                {
                    Id = id,
                    Name = name,
                    PhoneNumber = num,
                    AdditionalNumbers = phones,
                    PreferredSlot = r.GetInt32(3),
                    Notes = r.GetString(4),
                });
            }
        }
        return list;
    }
    public ContactEntry? GetContact(long id)
    {
        if (id <= 0) return null;
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = "SELECT id, name, phone_number, preferred_slot, notes FROM contacts WHERE id = $id;";
            cmd.Parameters.AddWithValue("$id", id);
            return ReadContact(cmd);
        }
    }
    public ContactEntry? GetContactByNumber(string number)
    {
        var norm = NormalizePeer(number);
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                SELECT c.id, c.name, c.phone_number, c.preferred_slot, c.notes
                FROM contact_phone_numbers n JOIN contacts c ON c.id = n.contact_id
                WHERE n.norm_number = $norm ORDER BY c.id LIMIT 1;
                """;
            cmd.Parameters.AddWithValue("$norm", norm);
            return ReadContact(cmd);
        }
    }
    private ContactEntry? ReadContact(SqliteCommand cmd)
    {
        ContactEntry? contact;
        using (var r = cmd.ExecuteReader())
        {
            if (!r.Read()) return null;
            contact = new ContactEntry
            {
                Id = r.GetInt64(0),
                Name = r.GetString(1),
                PhoneNumber = r.GetString(2),
                PreferredSlot = r.GetInt32(3),
                Notes = r.GetString(4),
            };
        }
        using var extra = _conn.CreateCommand();
        extra.CommandText = "SELECT phone_number FROM contact_numbers WHERE contact_id = $id ORDER BY id;";
        extra.Parameters.AddWithValue("$id", contact.Id);
        var phones = new List<string>();
        using var er = extra.ExecuteReader();
        while (er.Read()) phones.Add(er.GetString(0));
        contact.AdditionalNumbers = phones;
        return contact;
    }
    public string ResolveDisplayName(string number) => GetContactName(number) ?? number;
    public string? GetContactName(string number)
    {
        var norm = NormalizePeer(number);
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = """
                SELECT c.name FROM contact_phone_numbers n JOIN contacts c ON c.id = n.contact_id
                WHERE n.norm_number = $norm ORDER BY c.id LIMIT 1;
                """;
            cmd.Parameters.AddWithValue("$norm", norm);
            var obj = cmd.ExecuteScalar();
            return obj is string s && !string.IsNullOrWhiteSpace(s) ? s : null;
        }
    }
    public void Dispose() => _conn.Dispose();
}
