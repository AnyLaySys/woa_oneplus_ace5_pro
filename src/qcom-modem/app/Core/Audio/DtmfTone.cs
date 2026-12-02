namespace Modem.Core.Audio;
public static class DtmfTone
{
    public static byte[]? Create(char key)
    {
        int index = "123456789*0#".IndexOf(key);
        if (index < 0) return null;
        int[] rows = [697, 770, 852, 941];
        int[] columns = [1209, 1336, 1477];
        const int sampleRate = 48000, samples = sampleRate / 10, fade = sampleRate / 200;
        using var stream = new MemoryStream(44 + samples * 2);
        using var writer = new BinaryWriter(stream);
        writer.Write("RIFF"u8); writer.Write(36 + samples * 2); writer.Write("WAVEfmt "u8);
        writer.Write(16); writer.Write((short)1); writer.Write((short)1);
        writer.Write(sampleRate); writer.Write(sampleRate * 2); writer.Write((short)2); writer.Write((short)16);
        writer.Write("data"u8); writer.Write(samples * 2);
        for (int n = 0; n < samples; n++)
        {
            double envelope = Math.Min(1, Math.Min(n, samples - 1 - n) / (double)fade);
            double phase = 2 * Math.PI * n / sampleRate;
            double value = Math.Sin(rows[index / 3] * phase) + Math.Sin(columns[index % 3] * phase);
            writer.Write((short)(value * 0.2 * short.MaxValue * envelope));
        }
        return stream.ToArray();
    }
}
