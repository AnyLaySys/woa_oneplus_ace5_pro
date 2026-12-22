using System.ComponentModel;
using System.Runtime.InteropServices;

namespace USB.App;

internal sealed unsafe class TerminalSession : IDisposable
{
    private readonly object sync = new();
    private readonly Queue<byte[]> queue = new();
    private readonly byte[] esc = new byte[24];
    private int escLen;
    private long escTick;
    private nint pc, job, process, inWrite, outRead;
    private Thread? reader;
    private Task? closing;
    private bool closed, eof;

    public static void Run(UsbDriver driver, int session, byte[] read, byte[] write, int count, CancellationToken stop)
    {
        short cols = 120, rows = 30;
        byte[] initial = [];
        long deadline = Environment.TickCount64 + 150;
        var pending = new List<byte>();
        fixed (byte* rx = read, tx = write)
        {
            while (!stop.IsCancellationRequested && *(int*)rx == session)
            {
                for (int i = 0; i < count; i++) pending.Add(read[4 + i]);
                if (TryExtractResize(pending, ref cols, ref rows)) break;
                if (pending.Count > 0 && pending[0] != 0x1b || pending.Count > 1 && pending[1] != (byte)'_' || pending.Count > 2 && pending[2] != (byte)'R') break;
                if (Environment.TickCount64 >= deadline) break;
                Thread.Sleep(5);
                count = driver.ReadStream(rx, read.Length);
            }
            if (stop.IsCancellationRequested || *(int*)rx != session) return;
            if (pending.Count > 0) initial = pending.ToArray();
            using var term = new TerminalSession(cols, rows);
            if (initial.Length > 0) term.Feed(initial, 0, initial.Length);
            *(int*)tx = 14;
            *(int*)(tx + 4) = session;
            int n = 0;
            bool exitSent = false;
            while (!stop.IsCancellationRequested && *(int*)rx == session)
            {
                count = driver.ReadStream(rx, read.Length);
                if (*(int*)rx != session) break;
                if (count > 0) term.Feed(read, 4, count);
                term.FlushEscape();
                if (n == 0)
                {
                    if (term.TryDequeue(out byte[]? chunk, out bool done) && chunk != null)
                    {
                        chunk.CopyTo(write.AsSpan(8));
                        n = chunk.Length;
                    }
                    else if (done)
                    {
                        if (exitSent) break;
                        "\x1b_E\x1b\\"u8.CopyTo(write.AsSpan(8));
                        n = 5;
                        exitSent = true;
                    }
                }
                if (n != 0)
                {
                    try
                    {
                        if (driver.WriteStream(tx, 8 + n) != 0) n = 0;
                    }
                    catch (Win32Exception) { break; }
                }
                term.CheckExit();
                if (count == 0 && n == 0) Thread.Sleep(2);
            }
        }
    }

    private static bool TryExtractResize(List<byte> data, ref short cols, ref short rows)
    {
        if (data.Count < 8 || data[0] != 0x1b || data[1] != (byte)'_' || data[2] != (byte)'R') return false;
        int end = -1;
        for (int i = 3; i + 1 < data.Count; i++)
        {
            if (data[i] == 0x1b && data[i + 1] == (byte)'\\') { end = i; break; }
        }
        if (end < 0) return false;
        if (ParseSize(data, 3, end, out short c, out short r))
        {
            cols = c;
            rows = r;
            data.RemoveRange(0, end + 2);
            return true;
        }
        return false;
    }

    private static bool ParseSize(IReadOnlyList<byte> buf, int start, int end, out short cols, out short rows)
    {
        cols = rows = 0;
        int sep = -1;
        for (int i = start; i < end; i++)
        {
            if (buf[i] == (byte)';')
            {
                if (sep >= 0) return false;
                sep = i;
            }
            else if (buf[i] is < (byte)'0' or > (byte)'9') return false;
        }
        if (sep <= start || sep + 1 >= end) return false;
        int r = 0, c = 0;
        for (int i = start; i < sep; i++) { r = r * 10 + (buf[i] - '0'); if (r > 1000) return false; }
        for (int i = sep + 1; i < end; i++) { c = c * 10 + (buf[i] - '0'); if (c > 1000) return false; }
        if (r < 1 || c < 1) return false;
        rows = (short)r;
        cols = (short)c;
        return true;
    }

    private TerminalSession(short cols, short rows)
    {
        nint inRead = 0, outWrite = 0, attrList = 0, thread = 0;
        try
        {
            if (!CreatePipe(out inRead, out inWrite, 0, 0) || !CreatePipe(out outRead, out outWrite, 0, 0))
                throw new Win32Exception();
            int hr = CreatePseudoConsole(Pack(cols, rows), inRead, outWrite, 0, out pc);
            if (hr < 0) Marshal.ThrowExceptionForHR(hr);
            CloseHandle(inRead); inRead = 0;
            CloseHandle(outWrite); outWrite = 0;

            job = CreateJobObjectW(0, null);
            if (job == 0) throw new Win32Exception();
            byte* info = stackalloc byte[144];
            new Span<byte>(info, 144).Clear();
            *(uint*)(info + 16) = 0x2000;
            if (!SetInformationJobObject(job, 9, info, 144)) throw new Win32Exception();

            nint attrSize = 0;
            InitializeProcThreadAttributeList(0, 1, 0, ref attrSize);
            attrList = Marshal.AllocHGlobal(attrSize);
            if (!InitializeProcThreadAttributeList(attrList, 1, 0, ref attrSize)) throw new Win32Exception();
            if (!UpdateProcThreadAttribute(attrList, 0, 0x00020016, pc, nint.Size, 0, 0)) throw new Win32Exception();

            var si = new StartupInfoEx { Cb = sizeof(StartupInfoEx), Flags = 0x100, AttributeList = attrList };
            string exe = Path.Combine(Environment.SystemDirectory, "cmd.exe");
            string dir = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            if (string.IsNullOrEmpty(dir)) dir = Environment.SystemDirectory;
            if (!CreateProcessW(exe, null, 0, 0, false, 0x00080004, 0, dir, ref si, out ProcessInfo pi))
                throw new Win32Exception();
            process = pi.Process;
            thread = pi.Thread;
            if (!AssignProcessToJobObject(job, process)) throw new Win32Exception();
            if (ResumeThread(thread) == -1) throw new Win32Exception();
            CloseHandle(thread); thread = 0;

            reader = new Thread(ReadLoop) { IsBackground = true };
            reader.Start();
        }
        catch
        {
            if (thread != 0) CloseHandle(thread);
            if (inRead != 0) CloseHandle(inRead);
            if (outWrite != 0) CloseHandle(outWrite);
            Dispose();
            throw;
        }
        finally
        {
            if (attrList != 0)
            {
                DeleteProcThreadAttributeList(attrList);
                Marshal.FreeHGlobal(attrList);
            }
        }
    }

    private static uint Pack(short cols, short rows) => (uint)((ushort)cols | ((uint)(ushort)rows << 16));

    private void ReadLoop()
    {
        byte[] buf = new byte[16384];
        fixed (byte* p = buf)
        {
            while (ReadFile(outRead, p, buf.Length, out int n, 0) && n > 0)
            {
                lock (sync)
                {
                    while (!closed && queue.Count >= 64) Monitor.Wait(sync);
                    if (closed) continue;
                    queue.Enqueue(buf[..n]);
                }
            }
        }
        lock (sync) { eof = true; }
    }

    private bool TryDequeue(out byte[]? chunk, out bool done)
    {
        lock (sync)
        {
            if (queue.Count > 0)
            {
                chunk = queue.Dequeue();
                Monitor.PulseAll(sync);
                done = false;
                return true;
            }
            chunk = null;
            done = eof;
            return false;
        }
    }

    private void CheckExit()
    {
        if (closing != null || process == 0 || WaitForSingleObject(process, 0) != 0) return;
        nint h = pc;
        pc = 0;
        if (h != 0) closing = Task.Run(() => ClosePseudoConsole(h));
    }

    private void Feed(byte[] data, int offset, int length)
    {
        int i = offset, end = offset + length;
        while (i < end)
        {
            if (escLen == 0)
            {
                int next = Array.IndexOf(data, (byte)0x1b, i, end - i);
                if (next < 0) { WritePipe(data, i, end - i); return; }
                if (next > i) WritePipe(data, i, next - i);
                esc[0] = 0x1b;
                escLen = 1;
                escTick = Environment.TickCount64;
                i = next + 1;
                continue;
            }
            byte b = data[i++];
            if (AcceptEscape(b))
            {
                if (escLen > 2 && esc[1] != (byte)'_' && b is >= 0x40 and <= 0x7e)
                {
                    WritePipe(esc, 0, escLen);
                    escLen = 0;
                }
                else if (escLen >= 8 && esc[escLen - 2] == 0x1b && esc[escLen - 1] == (byte)'\\')
                {
                    if (ParseSize(esc, 3, escLen - 2, out short cols, out short rows) && pc != 0)
                        ResizePseudoConsole(pc, Pack(cols, rows));
                    escLen = 0;
                }
                continue;
            }
            WritePipe(esc, 0, escLen);
            escLen = 0;
            i--;
        }
    }

    private bool AcceptEscape(byte b)
    {
        if (escLen >= esc.Length) return false;
        bool ok = escLen switch
        {
            1 => b is (byte)'_' or (byte)'[' or (byte)'O',
            _ when esc[1] != (byte)'_' => b is >= 0x20 and <= 0x7e,
            2 => b == (byte)'R',
            _ when esc[escLen - 1] == 0x1b => b == (byte)'\\',
            _ => b is (>= (byte)'0' and <= (byte)'9') or (byte)';' or 0x1b,
        };
        if (!ok) return false;
        esc[escLen++] = b;
        return true;
    }

    private void FlushEscape()
    {
        if (escLen > 0 && Environment.TickCount64 - escTick >= 15)
        {
            WritePipe(esc, 0, escLen);
            escLen = 0;
        }
    }

    private void WritePipe(byte[] data, int offset, int length)
    {
        fixed (byte* p = data)
        {
            int sent = 0;
            while (sent < length && WriteFile(inWrite, p + offset + sent, length - sent, out int n, 0) && n > 0)
                sent += n;
        }
    }

    public void Dispose()
    {
        lock (sync)
        {
            closed = true;
            Monitor.PulseAll(sync);
        }
        if (job != 0) { CloseHandle(job); job = 0; }
        if (process != 0) { CloseHandle(process); process = 0; }
        if (reader == null && outRead != 0) { CloseHandle(outRead); outRead = 0; }
        if (pc != 0) { ClosePseudoConsole(pc); pc = 0; }
        closing?.Wait();
        reader?.Join();
        if (inWrite != 0) { CloseHandle(inWrite); inWrite = 0; }
        if (outRead != 0) { CloseHandle(outRead); outRead = 0; }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct StartupInfoEx
    {
        public int Cb;
        public nint Reserved, Desktop, Title;
        public int X, Y, XSize, YSize, XCountChars, YCountChars, FillAttribute, Flags;
        public short ShowWindow, Reserved2;
        public nint Reserved3, StdInput, StdOutput, StdError;
        public nint AttributeList;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ProcessInfo
    {
        public nint Process, Thread;
        public int ProcessId, ThreadId;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CreatePipe(out nint read, out nint write, nint attr, int size);
    [DllImport("kernel32.dll")]
    private static extern int CreatePseudoConsole(uint size, nint input, nint output, uint flags, out nint handle);
    [DllImport("kernel32.dll")]
    private static extern int ResizePseudoConsole(nint handle, uint size);
    [DllImport("kernel32.dll")]
    private static extern void ClosePseudoConsole(nint handle);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern nint CreateJobObjectW(nint attr, string? name);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool SetInformationJobObject(nint job, int infoClass, void* info, int length);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool AssignProcessToJobObject(nint job, nint process);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool InitializeProcThreadAttributeList(nint list, int count, int flags, ref nint size);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool UpdateProcThreadAttribute(nint list, int flags, nint attr, nint value, nint size, nint prev, nint retSize);
    [DllImport("kernel32.dll")]
    private static extern void DeleteProcThreadAttributeList(nint list);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool CreateProcessW(string app, char* cmd, nint procAttr, nint threadAttr, bool inherit, uint flags, nint env, string dir, ref StartupInfoEx si, out ProcessInfo pi);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern int ResumeThread(nint thread);
    [DllImport("kernel32.dll")]
    private static extern uint WaitForSingleObject(nint handle, uint ms);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool ReadFile(nint file, byte* buf, int length, out int read, nint overlapped);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool WriteFile(nint file, byte* buf, int length, out int written, nint overlapped);
    [DllImport("kernel32.dll")]
    private static extern bool CloseHandle(nint handle);
}
