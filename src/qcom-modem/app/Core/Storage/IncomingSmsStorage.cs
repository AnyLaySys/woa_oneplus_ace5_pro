using Microsoft.Data.Sqlite;
using Modem.Core.Models;
using Modem.Core.Sms;
namespace Modem.Core.Storage;
public sealed partial class PhoneDatabase
{
    public SmsReceiveResult? StoreIncomingSms(IncomingSmsEvent ev, string carrier = "")
    {
        bool multipart = MultipartSmsAssembler.IsMultipart(ev);
        int total = multipart ? ev.ConcatTotal : 1;
        int seq = multipart ? ev.ConcatSeq : 1;
        int reference = multipart ? ev.ConcatRef : -1;
        string peer = string.IsNullOrWhiteSpace(ev.From) ? "未知号码" : ev.From;
        string norm = NormalizePeer(peer);
        var time = MultipartSmsAssembler.GetMessageTime(ev.Timestamp, DateTimeOffset.Now);
        long sent = time.ToUnixTimeSeconds();
        lock (_lock)
        {
            bool blocked = IsPeerBlocked(peer);
            using var tx = _conn.BeginTransaction();
            long groupId = 0, messageId = 0;
            using (var find = _conn.CreateCommand())
            {
                find.Transaction = tx;
                find.CommandText = """
                    SELECT g.id, g.message_id, p.body, m.is_blocked FROM sms_receive_groups g
                    JOIN sms_messages m ON m.id = g.message_id
                    LEFT JOIN sms_receive_parts p ON p.group_id = g.id AND p.seq = $seq
                    WHERE g.norm_peer = $norm AND g.slot_id = $slot AND g.iccid = $iccid
                      AND g.concat_ref = $ref AND g.total = $total
                      AND ABS(g.sent_at - $sent) <= $window
                      AND (p.body IS NULL OR p.body = $body)
                    ORDER BY CASE WHEN p.body = $body THEN 0 ELSE 1 END, ABS(g.sent_at - $sent), g.id DESC;
                    """;
                find.Parameters.AddWithValue("$seq", seq);
                find.Parameters.AddWithValue("$norm", norm);
                find.Parameters.AddWithValue("$slot", ev.Slot);
                find.Parameters.AddWithValue("$iccid", ev.Iccid);
                find.Parameters.AddWithValue("$ref", reference);
                find.Parameters.AddWithValue("$total", total);
                find.Parameters.AddWithValue("$sent", sent);
                find.Parameters.AddWithValue("$window", multipart ? 300 : 0);
                find.Parameters.AddWithValue("$body", ev.Text);
                using var reader = find.ExecuteReader();
                if (reader.Read())
                {
                    if (!reader.IsDBNull(2)) return null;
                    groupId = reader.GetInt64(0);
                    messageId = reader.GetInt64(1);
                    blocked |= reader.GetInt32(3) != 0;
                }
            }
            if (groupId == 0)
            {
                using var create = _conn.CreateCommand();
                create.Transaction = tx;
                create.CommandText = """
                    INSERT INTO sms_messages(peer_number, norm_peer, slot_id, iccid, carrier,
                                             is_outgoing, body, created_at, is_read, delivery_status, is_blocked)
                    VALUES($peer, $norm, $slot, $iccid, $carrier, 0, '', $time, $blocked, 'receiving', $blocked);
                    SELECT last_insert_rowid();
                    """;
                create.Parameters.AddWithValue("$blocked", blocked);
                create.Parameters.AddWithValue("$peer", peer);
                create.Parameters.AddWithValue("$norm", norm);
                create.Parameters.AddWithValue("$slot", ev.Slot);
                create.Parameters.AddWithValue("$iccid", ev.Iccid);
                create.Parameters.AddWithValue("$carrier", carrier);
                create.Parameters.AddWithValue("$time", time.ToString("O"));
                messageId = (long)create.ExecuteScalar()!;
                using var group = _conn.CreateCommand();
                group.Transaction = tx;
                group.CommandText = """
                    INSERT INTO sms_receive_groups(message_id, norm_peer, slot_id, iccid, concat_ref, total, sent_at, source_time)
                    VALUES($id, $norm, $slot, $iccid, $ref, $total, $sent, $source);
                    SELECT last_insert_rowid();
                    """;
                group.Parameters.AddWithValue("$id", messageId);
                group.Parameters.AddWithValue("$norm", norm);
                group.Parameters.AddWithValue("$slot", ev.Slot);
                group.Parameters.AddWithValue("$iccid", ev.Iccid);
                group.Parameters.AddWithValue("$ref", reference);
                group.Parameters.AddWithValue("$total", total);
                group.Parameters.AddWithValue("$sent", sent);
                group.Parameters.AddWithValue("$source", ev.Timestamp);
                groupId = (long)group.ExecuteScalar()!;
            }
            using (var part = _conn.CreateCommand())
            {
                part.Transaction = tx;
                part.CommandText = "INSERT INTO sms_receive_parts(group_id, seq, body) VALUES($group, $seq, $body);";
                part.Parameters.AddWithValue("$group", groupId);
                part.Parameters.AddWithValue("$seq", seq);
                part.Parameters.AddWithValue("$body", ev.Text);
                part.ExecuteNonQuery();
            }
            var parts = new Dictionary<int, string>();
            using (var read = _conn.CreateCommand())
            {
                read.Transaction = tx;
                read.CommandText = "SELECT seq, body FROM sms_receive_parts WHERE group_id = $group;";
                read.Parameters.AddWithValue("$group", groupId);
                using var r = read.ExecuteReader();
                while (r.Read()) parts[r.GetInt32(0)] = r.GetString(1);
            }
            string body = string.Concat(Enumerable.Range(1, total)
                .Select(i => parts.TryGetValue(i, out var text) ? text : $"【第 {i} 段待接收】"));
            bool complete = parts.Count == total;
            using (var update = _conn.CreateCommand())
            {
                update.Transaction = tx;
                update.CommandText = """
                    UPDATE sms_messages SET body = $body, delivery_status = $status, is_blocked = $blocked,
                        is_read = CASE WHEN $blocked = 1 THEN 1 ELSE is_read END,
                        created_at = CASE WHEN julianday(created_at) > julianday($time) THEN $time ELSE created_at END
                    WHERE id = $id;
                    """;
                update.Parameters.AddWithValue("$blocked", blocked);
                update.Parameters.AddWithValue("$body", body);
                update.Parameters.AddWithValue("$status", complete ? "received" : "receiving");
                update.Parameters.AddWithValue("$time", time.ToString("O"));
                update.Parameters.AddWithValue("$id", messageId);
                update.ExecuteNonQuery();
            }
            tx.Commit();
            return new SmsReceiveResult(new SmsMessageRecord
            {
                Id = messageId, PeerNumber = peer, SlotId = ev.Slot, Iccid = ev.Iccid, Carrier = carrier,
                Body = body, CreatedAt = time, DeliveryStatus = complete ? "received" : "receiving",
                TotalParts = total, ReceivedParts = parts.Count, IsBlocked = blocked, IsRead = blocked,
            }, complete && !blocked);
        }
    }
}
