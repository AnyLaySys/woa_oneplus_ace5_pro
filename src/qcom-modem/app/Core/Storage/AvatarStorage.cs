using Microsoft.Data.Sqlite;

namespace Modem.Core.Storage;

public sealed partial class PhoneDatabase
{
    public byte[]? GetAvatar(string peer, long contactId)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = contactId > 0 ? """
                SELECT COALESCE(
                    (SELECT image FROM contact_avatars WHERE contact_id = $id),
                    (SELECT a.image FROM contact_phone_numbers n
                     JOIN peer_avatars a ON a.norm_peer = n.norm_number
                     JOIN contacts c ON c.id = n.contact_id
                     WHERE c.id = $id
                     ORDER BY n.norm_number <> c.norm_number, n.norm_number LIMIT 1)
                );
                """ : "SELECT image FROM peer_avatars WHERE norm_peer = $peer;";
            if (contactId > 0) cmd.Parameters.AddWithValue("$id", contactId);
            else cmd.Parameters.AddWithValue("$peer", NormalizePeer(peer));
            return cmd.ExecuteScalar() as byte[];
        }
    }

    public void SetAvatar(string peer, long contactId, byte[] image)
    {
        lock (_lock)
        {
            using var cmd = _conn.CreateCommand();
            cmd.CommandText = contactId > 0 ? """
                INSERT INTO contact_avatars(contact_id, image)
                SELECT id, $image FROM contacts WHERE id = $id
                ON CONFLICT(contact_id) DO UPDATE SET image = excluded.image;
                """ : """
                INSERT INTO peer_avatars(norm_peer, image) VALUES ($peer, $image)
                ON CONFLICT(norm_peer) DO UPDATE SET image = excluded.image;
                """;
            if (contactId > 0) cmd.Parameters.AddWithValue("$id", contactId);
            else cmd.Parameters.AddWithValue("$peer", NormalizePeer(peer));
            cmd.Parameters.Add("$image", SqliteType.Blob).Value = image;
            cmd.ExecuteNonQuery();
        }
    }
}
