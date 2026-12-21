using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
using static System.Buffers.Binary.BinaryPrimitives;

namespace USB.App;

internal sealed class Lun
{
    public readonly SafeFileHandle Media;
    private readonly int sector;
    private readonly uint blocks;
    private readonly bool cd;
    public readonly bool ReadOnly;
    private bool ejected;
    private int sense;

    public unsafe Lun(string path, int mode, long size)
    {
        cd = mode == 2;
        ReadOnly = mode == 2;
        bool raw = mode is 1 or 3;
        if (raw)
        {
            ReadOnly = path + @"\" == Path.GetPathRoot(Environment.SystemDirectory);
            if (ReadOnly && mode == 1) throw new IOException(MainWindow.Text("请选择非系统数据分区", "Select a non-system data volume"));
            path = @"\\.\" + path;
        }
        bool create = mode == 0 && !File.Exists(path);
        try
        {
            if (ReadOnly) Media = OpenRead(path, raw);
            else
            {
                try
                {
                    Media = File.OpenHandle(path, create ? FileMode.CreateNew : FileMode.Open, FileAccess.ReadWrite,
                        raw ? FileShare.ReadWrite : FileShare.None, FileOptions.WriteThrough);
                    if (raw && !DeviceIoControl(Media, 0x90018, null, 0, null, 0, out _, null)) throw new Win32Exception();
                }
                catch (Exception ex) when (mode == 3 && ex is IOException or UnauthorizedAccessException or Win32Exception)
                {
                    Media?.Dispose();
                    ReadOnly = true;
                    Media = OpenRead(path, true);
                }
            }
            sector = cd ? 2048 : 512;
            if (raw)
            {
                long length;
                int* geometry = stackalloc int[6];
                if (!DeviceIoControl(Media, 0x7405c, null, 0, &length, 8, out _, null) ||
                    !DeviceIoControl(Media, 0x70000, null, 0, geometry, 24, out _, null))
                    throw new Win32Exception();
                size = length;
                sector = geometry[5];
            }
            else if (create) RandomAccess.SetLength(Media, size);
            else size = RandomAccess.GetLength(Media);
            if (sector is not (512 or 2048 or 4096) || size < sector || size % sector != 0)
                throw new InvalidDataException();
            blocks = checked((uint)(size / sector));
        }
        catch
        {
            Media?.Dispose();
            if (create && Media != null) File.Delete(path);
            throw;
        }
    }

    private static SafeFileHandle OpenRead(string path, bool raw) =>
        File.OpenHandle(path, FileMode.Open, FileAccess.Read, raw ? FileShare.ReadWrite : FileShare.None);

    public void Reset()
    {
        ejected = false;
        sense = 0;
    }

    public delegate int TransferBlock(bool send, Span<byte> buffer, bool shortPacket = false);

    public bool Command(Span<byte> packet, Span<byte> data, TransferBlock transfer, int units)
    {
        var c = packet[15..31];
        uint remaining = ReadUInt32LittleEndian(packet[8..]);
        bool input = packet[12] == 128;
        int error = 0, count = 0;
        data[..256].Clear();
        try
        {
            if (packet[13] >= units) error = 0x052500;
            else if (ejected && c[0] is not (3 or 18 or 27 or 0xa0)) error = 0x023a00;
            else switch (c[0])
            {
                case 0x00: case 0x1e: break;
                case 0x03:
                    data[0] = 0x70;
                    data[2] = (byte)(sense >> 16);
                    data[7] = 10;
                    data[12] = (byte)(sense >> 8);
                    data[13] = (byte)sense;
                    sense = 0;
                    count = Math.Min(18, (int)c[4]);
                    break;
                case 0xa0:
                    data[3] = (byte)(units * 8);
                    for (byte i = 0; i < units; i++) data[9 + i * 8] = i;
                    count = 8 + units * 8;
                    break;
                case 0x12:
                    data[0] = cd ? (byte)5 : (byte)0;
                    if ((c[1] & 1) != 0)
                    {
                        data[1] = c[2];
                        if (c[2] == 0)
                        {
                            data[3] = 2;
                            data[5] = 0x80;
                            count = 6;
                        }
                        else if (c[2] == 0x80)
                        {
                            data[3] = 8;
                            "USB08751"u8.CopyTo(data[4..]);
                            if (units > 1) data[11] = "0123456789ABCDEF"u8[packet[13]];
                            count = 12;
                        }
                        else error = 0x052400;
                    }
                    else
                    {
                        data[1] = 128;
                        data[2] = 5;
                        data[3] = 2;
                        data[4] = 31;
                        (cd ? "OnePlus USB CD-ROM      1.00"u8 : "OnePlus USB Disk        1.00"u8).CopyTo(data[8..]);
                        count = 36;
                    }
                    count = Math.Min(count, c[4]);
                    break;
                case 0x1b:
                    if ((c[4] & 2) != 0)
                    {
                        if (!ReadOnly) RandomAccess.FlushToDisk(Media);
                        ejected = (c[4] & 1) == 0;
                    }
                    break;
                case 0x1a: case 0x5a:
                    bool wide = c[0] == 0x5a;
                    count = wide ? 8 : 4;
                    if (ReadOnly) data[wide ? 3 : 2] = 128;
                    int page = c[2] & 63;
                    if (cd && page is 42 or 63)
                    {
                        data[count] = 42;
                        data[count + 1] = 18;
                        data[count + 6] = 0x29;
                        count += 20;
                    }
                    else if (!cd && page is 8 or 63)
                    {
                        data[count] = 8;
                        data[count + 1] = 18;
                        count += 20;
                    }
                    else if (page != 0) error = 0x052400;
                    data[wide ? 1 : 0] = (byte)(count - (wide ? 2 : 1));
                    break;
                case 0x23:
                    data[3] = 8;
                    WriteUInt32BigEndian(data[4..], blocks);
                    data[8] = 2;
                    WriteUInt16BigEndian(data[10..], (ushort)sector);
                    count = 12;
                    break;
                case 0x25:
                    WriteUInt32BigEndian(data, blocks - 1);
                    WriteInt32BigEndian(data[4..], sector);
                    count = 8;
                    break;
                case 0x35:
                    if (!ReadOnly) RandomAccess.FlushToDisk(Media);
                    break;
                case 0x43 when cd:
                    int format = c[2] & 15;
                    if (format > 1) { error = 0x052400; break; }
                    bool lead = c[6] == 0xaa;
                    count = format == 1 || lead ? 12 : 20;
                    data[1] = (byte)(count - 2);
                    data[2] = data[3] = 1;
                    for (int i = 4; i < count; i += 8)
                    {
                        data[i + 1] = 0x14;
                        data[i + 2] = lead ? (byte)0xaa : (byte)1;
                        uint address = lead ? blocks : 0;
                        if ((c[1] & 2) != 0)
                        {
                            address += 150;
                            data[i + 5] = (byte)(address / 4500);
                            data[i + 6] = (byte)(address / 75 % 60);
                            data[i + 7] = (byte)(address % 75);
                        }
                        else WriteUInt32BigEndian(data[(i + 4)..], address);
                        lead = true;
                    }
                    break;
                case 0x46 when cd:
                    data[3] = 4;
                    data[7] = 8;
                    count = 8;
                    break;
                case 0x28: case 0x2a: case 0xa8: case 0xaa: case 0x88: case 0x8a:
                    bool read = (c[0] & 2) == 0;
                    ulong lba = c[0] is 0x88 or 0x8a ? ReadUInt64BigEndian(c[2..]) : ReadUInt32BigEndian(c[2..]);
                    uint length = c[0] < 128 ? ReadUInt16BigEndian(c[7..]) : ReadUInt32BigEndian(c[(c[0] < 160 ? 10 : 6)..]);
                    if (!read && ReadOnly) error = 0x072700;
                    else if (lba > blocks || length > blocks - lba) error = 0x052100;
                    else if (read != input || (long)length * sector != remaining) error = 0x052400;
                    else
                    {
                        long offset = (long)lba * sector;
                        while (remaining > 0)
                        {
                            int n = (int)Math.Min(remaining, (uint)data.Length);
                            if (read && RandomAccess.Read(Media, data[..n], offset) != n) throw new IOException();
                            if (transfer(read, data[..n]) != n) return false;
                            remaining -= (uint)n;
                            if (!read) RandomAccess.Write(Media, data[..n], offset);
                            offset += n;
                        }
                    }
                    break;
                default: error = 0x052000; break;
            }
        }
        catch (IOException) { error = 0x031100; }
        if (remaining > 0)
        {
            if (input && count > 0 && error == 0)
            {
                count = (int)Math.Min((uint)count, remaining);
                if (transfer(true, data[..count], count < remaining && count % 512 == 0) != count) return false;
                remaining -= (uint)count;
            }
            else
            {
                if (error == 0) error = 0x052400;
                if (input) data.Clear();
                for (uint left = remaining; left > 0;)
                {
                    int n = (int)Math.Min(left, (uint)data.Length);
                    if (transfer(input, data[..n]) != n) return false;
                    left -= (uint)n;
                }
            }
        }
        if (error != 0) sense = error;
        packet[3] = 83;
        WriteUInt32LittleEndian(packet[8..], remaining);
        packet[12] = error == 0 ? (byte)0 : (byte)1;
        return transfer(true, packet[..13]) == 13;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern unsafe bool DeviceIoControl(SafeFileHandle file, uint code, void* input, int size, void* data, int length, out int bytes, void* op);
}
