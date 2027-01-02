// The PC side of melonDS NX2's USB test link (src/frontend/switch2/UsbLink.h). Windows only: it talks to the Switch through the
// WinUSB driver (installed once for VID 057E PID 3001 with Zadig). Built by
// tools/switch2-link.sh with the C# compiler that comes with Windows
// (.NET Framework 4, C# 5: no newer syntax here).
//
//   nx2link [--cwd DIR] [--root UNC] [--timeout SEC] COMMAND [ARGS...]
//   nx2link ... script FILE      (one command per line, "-" for stdin)
//
// Commands handled here (local files): screen OUT.png, display OUT.png,
// get REMOTE LOCAL, put LOCAL REMOTE, update NRO [ROM], restart [ROM],
// waitready [SEC], devices. Every other line goes to the Switch as it is.

using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

static class Native
{
    public const uint DIGCF_PRESENT = 0x2, DIGCF_ALLCLASSES = 0x4, DIGCF_DEVICEINTERFACE = 0x10;
    public const uint SPDRP_DEVICEDESC = 0x0, SPDRP_HARDWAREID = 0x1, SPDRP_SERVICE = 0x4;
    public const uint DICS_FLAG_GLOBAL = 1, DIREG_DEV = 1;
    public const int KEY_READ = 0x20019;
    public static readonly IntPtr INVALID = new IntPtr(-1);

    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA { public uint cbSize; public Guid ClassGuid; public uint DevInst; public IntPtr Reserved; }
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVICE_INTERFACE_DATA { public uint cbSize; public Guid InterfaceClassGuid; public uint Flags; public IntPtr Reserved; }
    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    public struct USB_INTERFACE_DESCRIPTOR
    {
        public byte bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting, bNumEndpoints;
        public byte bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface;
    }
    [StructLayout(LayoutKind.Sequential)]
    public struct WINUSB_PIPE_INFORMATION { public int PipeType; public byte PipeId; public ushort MaximumPacketSize; public byte Interval; }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true, EntryPoint = "SetupDiGetClassDevsW")]
    public static extern IntPtr SetupDiGetClassDevs(ref Guid classGuid, string enumerator, IntPtr parent, uint flags);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true, EntryPoint = "SetupDiGetClassDevsW")]
    public static extern IntPtr SetupDiGetClassDevsAll(IntPtr classGuid, string enumerator, IntPtr parent, uint flags);
    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiEnumDeviceInfo(IntPtr set, uint index, ref SP_DEVINFO_DATA data);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true, EntryPoint = "SetupDiGetDeviceInstanceIdW")]
    public static extern bool SetupDiGetDeviceInstanceId(IntPtr set, ref SP_DEVINFO_DATA data, StringBuilder id, uint size, out uint required);
    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiEnumDeviceInterfaces(IntPtr set, IntPtr devInfo, ref Guid guid, uint index, ref SP_DEVICE_INTERFACE_DATA data);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true, EntryPoint = "SetupDiGetDeviceInterfaceDetailW")]
    public static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr set, ref SP_DEVICE_INTERFACE_DATA data, IntPtr detail, uint size, out uint required, IntPtr devInfo);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true, EntryPoint = "SetupDiGetDeviceRegistryPropertyW")]
    public static extern bool SetupDiGetDeviceRegistryProperty(IntPtr set, ref SP_DEVINFO_DATA data, uint property, out uint regType, byte[] buffer, uint size, out uint required);
    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern IntPtr SetupDiOpenDevRegKey(IntPtr set, ref SP_DEVINFO_DATA data, uint scope, uint profile, uint keyType, int samDesired);
    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr security, uint disposition, uint flags, IntPtr template);

    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_Initialize(SafeFileHandle device, out IntPtr handle);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_Free(IntPtr handle);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_QueryInterfaceSettings(IntPtr handle, byte alt, out USB_INTERFACE_DESCRIPTOR desc);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_QueryPipe(IntPtr handle, byte alt, byte index, out WINUSB_PIPE_INFORMATION pipe);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_SetPipePolicy(IntPtr handle, byte pipe, uint policy, uint length, ref uint value);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_ReadPipe(IntPtr handle, byte pipe, byte[] buffer, uint length, out uint transferred, IntPtr overlapped);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_WritePipe(IntPtr handle, byte pipe, byte[] buffer, uint length, out uint transferred, IntPtr overlapped);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_FlushPipe(IntPtr handle, byte pipe);
    [DllImport("winusb.dll", SetLastError = true)]
    public static extern bool WinUsb_ResetPipe(IntPtr handle, byte pipe);
}

class LinkException : Exception
{
    public LinkException(string message) : base(message) { }
}

// One device found by its hardware ID.
class DeviceEntry
{
    public string Description = "", Service = "", HardwareId = "", Serial = "";
    public List<string> InterfaceGuids = new List<string>();
}

class Link : IDisposable
{
    public const string HardwareId = "VID_057E&PID_3001";
    // The serial numbers the two consoles' builds give (UsbLink.cpp). Which
    // one this run talks to: --device sw2 | sw1 | a serial number; with none,
    // the Switch 2 when both are there.
    public const string SerialSwitch2 = "NX2LINK1", SerialSwitch1 = "NX1LINK1";
    public static string Wanted = null;

    public static string SerialOf(string name)
    {
        string n = name.Trim().ToUpperInvariant();
        if (n == "SW2" || n == "SWITCH2") return SerialSwitch2;
        if (n == "SW1" || n == "SWITCH1") return SerialSwitch1;
        return n;
    }

    public static string NameOf(string serial)
    {
        if (serial == SerialSwitch2) return "sw2";
        if (serial == SerialSwitch1) return "sw1";
        return serial;
    }
    const uint Magic = 0x4C32584E; // "NX2L"
    const int Chunk = 1024 * 1024;
    const uint PIPE_TRANSFER_TIMEOUT = 0x03;
    static readonly Guid UsbDeviceInterface = new Guid("A5DCBF10-6530-11D2-901F-00C04FB951ED");

    SafeFileHandle File;
    IntPtr Usb = IntPtr.Zero;
    byte PipeIn, PipeOut;
    uint Seq = (uint)Environment.TickCount;
    byte[] Rx = new byte[Chunk];
    int RxPos, RxLen;

    public static List<DeviceEntry> FindDevices()
    {
        List<DeviceEntry> found = new List<DeviceEntry>();
        IntPtr set = Native.SetupDiGetClassDevsAll(IntPtr.Zero, "USB", IntPtr.Zero, Native.DIGCF_PRESENT | Native.DIGCF_ALLCLASSES);
        if (set == Native.INVALID)
            return found;
        try
        {
            Native.SP_DEVINFO_DATA info = new Native.SP_DEVINFO_DATA();
            info.cbSize = (uint)Marshal.SizeOf(typeof(Native.SP_DEVINFO_DATA));
            for (uint i = 0; Native.SetupDiEnumDeviceInfo(set, i, ref info); i++)
            {
                string ids = Property(set, ref info, Native.SPDRP_HARDWAREID);
                if (ids.ToUpperInvariant().IndexOf(HardwareId) < 0)
                    continue;
                DeviceEntry d = new DeviceEntry();
                d.HardwareId = ids.Split('\0')[0];
                // The instance id ends with the serial number: USB\VID_057E&PID_3001\NX2LINK1
                StringBuilder inst = new StringBuilder(512);
                uint instNeed;
                if (Native.SetupDiGetDeviceInstanceId(set, ref info, inst, (uint)inst.Capacity, out instNeed))
                {
                    string id = inst.ToString();
                    d.Serial = id.Substring(id.LastIndexOf('\\') + 1).ToUpperInvariant();
                }
                d.Description = Property(set, ref info, Native.SPDRP_DEVICEDESC).Trim('\0');
                d.Service = Property(set, ref info, Native.SPDRP_SERVICE).Trim('\0');
                IntPtr key = Native.SetupDiOpenDevRegKey(set, ref info, Native.DICS_FLAG_GLOBAL, 0, Native.DIREG_DEV, Native.KEY_READ);
                if (key != Native.INVALID)
                {
                    using (RegistryKey rk = RegistryKey.FromHandle(new SafeRegistryHandle(key, true)))
                    {
                        string[] many = rk.GetValue("DeviceInterfaceGUIDs") as string[];
                        string one = rk.GetValue("DeviceInterfaceGUID") as string;
                        if (many != null)
                            d.InterfaceGuids.AddRange(many);
                        if (!string.IsNullOrEmpty(one))
                            d.InterfaceGuids.Add(one);
                    }
                }
                found.Add(d);
            }
        }
        finally { Native.SetupDiDestroyDeviceInfoList(set); }
        return found;
    }

    static string Property(IntPtr set, ref Native.SP_DEVINFO_DATA info, uint prop)
    {
        byte[] buf = new byte[2048];
        uint type, need;
        if (!Native.SetupDiGetDeviceRegistryProperty(set, ref info, prop, out type, buf, (uint)buf.Length, out need))
            return "";
        return Encoding.Unicode.GetString(buf, 0, (int)Math.Min(need, (uint)buf.Length));
    }

    static List<string> InterfacePaths(Guid guid)
    {
        List<string> paths = new List<string>();
        IntPtr set = Native.SetupDiGetClassDevs(ref guid, null, IntPtr.Zero, Native.DIGCF_PRESENT | Native.DIGCF_DEVICEINTERFACE);
        if (set == Native.INVALID)
            return paths;
        try
        {
            Native.SP_DEVICE_INTERFACE_DATA data = new Native.SP_DEVICE_INTERFACE_DATA();
            data.cbSize = (uint)Marshal.SizeOf(typeof(Native.SP_DEVICE_INTERFACE_DATA));
            for (uint i = 0; Native.SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, i, ref data); i++)
            {
                uint need;
                Native.SetupDiGetDeviceInterfaceDetail(set, ref data, IntPtr.Zero, 0, out need, IntPtr.Zero);
                if (need == 0)
                    continue;
                IntPtr detail = Marshal.AllocHGlobal((int)need);
                try
                {
                    Marshal.WriteInt32(detail, IntPtr.Size == 8 ? 8 : 6);
                    if (Native.SetupDiGetDeviceInterfaceDetail(set, ref data, detail, need, out need, IntPtr.Zero))
                        paths.Add(Marshal.PtrToStringUni(new IntPtr(detail.ToInt64() + 4)));
                }
                finally { Marshal.FreeHGlobal(detail); }
            }
        }
        finally { Native.SetupDiDestroyDeviceInfoList(set); }
        return paths;
    }

    // Opens the link, or returns null with why in reason.
    public static Link Open(out string reason)
    {
        reason = "";
        List<DeviceEntry> devices = FindDevices();
        if (Wanted != null)
            devices.RemoveAll(delegate(DeviceEntry d) { return d.Serial != Wanted; });
        else // the Switch 2 first
            devices.Sort(delegate(DeviceEntry a, DeviceEntry b) { return (a.Serial == SerialSwitch2 ? 0 : 1) - (b.Serial == SerialSwitch2 ? 0 : 1); });
        if (devices.Count == 0)
        {
            reason = "no USB device " + HardwareId + (Wanted != null ? " with the serial number " + Wanted + " (" + NameOf(Wanted) + ")" : "") +
                     " (is melonDS running with debug.usb_link = 1 in config.ini, the cable in?)";
            return null;
        }
        List<Guid> guids = new List<Guid>();
        foreach (DeviceEntry d in devices)
            foreach (string g in d.InterfaceGuids)
            {
                Guid guid;
                if (Guid.TryParse(g.Trim(), out guid) && !guids.Contains(guid))
                    guids.Add(guid);
            }
        guids.Add(UsbDeviceInterface);
        string lastError = "";
        foreach (DeviceEntry device in devices)
        foreach (Guid guid in guids)
            foreach (string path in InterfacePaths(guid))
            {
                string upper = path.ToUpperInvariant();
                if (upper.IndexOf(HardwareId) < 0 || upper.IndexOf("#" + device.Serial + "#") < 0)
                    continue;
                Link link = new Link();
                string err = link.TryOpen(path);
                if (err == null)
                    return link;
                link.Dispose();
                lastError = err;
            }
        DeviceEntry first = devices[0];
        reason = "found \"" + first.Description + "\" (driver: " + (first.Service == "" ? "none" : first.Service) + ")";
        if (!first.Service.Equals("WinUSB", StringComparison.OrdinalIgnoreCase))
            reason += ": install the WinUSB driver for it once with Zadig (Options > List All Devices, \"melonDS NX2 link\", WinUSB, Install Driver)";
        else
            reason += " but it did not open" + (lastError == "" ? "" : ": " + lastError);
        return null;
    }

    string TryOpen(string path)
    {
        File = Native.CreateFile(path, 0xC0000000, 3, IntPtr.Zero, 3, 0x80 | 0x40000000, IntPtr.Zero);
        if (File.IsInvalid)
            return "CreateFile error " + Marshal.GetLastWin32Error();
        if (!Native.WinUsb_Initialize(File, out Usb))
        {
            Usb = IntPtr.Zero;
            return "WinUsb_Initialize error " + Marshal.GetLastWin32Error();
        }
        Native.USB_INTERFACE_DESCRIPTOR desc;
        if (!Native.WinUsb_QueryInterfaceSettings(Usb, 0, out desc))
            return "WinUsb_QueryInterfaceSettings error " + Marshal.GetLastWin32Error();
        for (byte i = 0; i < desc.bNumEndpoints; i++)
        {
            Native.WINUSB_PIPE_INFORMATION pipe;
            if (!Native.WinUsb_QueryPipe(Usb, 0, i, out pipe) || pipe.PipeType != 2) // bulk
                continue;
            if ((pipe.PipeId & 0x80) != 0)
                PipeIn = pipe.PipeId;
            else
                PipeOut = pipe.PipeId;
        }
        if (PipeIn == 0 || PipeOut == 0)
            return "no bulk endpoints";
        // What an earlier run left unread.
        Native.WinUsb_FlushPipe(Usb, PipeIn);
        return null;
    }

    public void Dispose()
    {
        if (Usb != IntPtr.Zero)
            Native.WinUsb_Free(Usb);
        Usb = IntPtr.Zero;
        if (File != null)
            File.Dispose();
        File = null;
    }

    void SetTimeout(byte pipe, int ms)
    {
        uint v = (uint)ms;
        Native.WinUsb_SetPipePolicy(Usb, pipe, PIPE_TRANSFER_TIMEOUT, 4, ref v);
    }

    // A run that was cut off in the middle of a transfer (the program killed)
    // leaves the link out of step: the Switch still sends or waits for the
    // rest, and the endpoint stays halted (error 31, then no answer at all)
    // until the host resets its pipe. Pings until one is answered; the
    // command itself goes out only then. Null, or why it did not work.
    public string Sync(int timeoutMs)
    {
        Stopwatch clock = Stopwatch.StartNew();
        for (;;)
        {
            string why;
            try
            {
                byte[] reply;
                if (Call("ping", 1000, out reply).StartsWith("ok"))
                    return null;
                why = "ping was refused";
            }
            catch (LinkException e) { why = e.Message; }
            if (clock.ElapsedMilliseconds >= timeoutMs)
                return why;
            Native.WinUsb_ResetPipe(Usb, PipeIn);
            Native.WinUsb_ResetPipe(Usb, PipeOut);
            // What the cut-off run did not read, up to a pause.
            SetTimeout(PipeIn, 300);
            uint got;
            while (clock.ElapsedMilliseconds < timeoutMs &&
                   Native.WinUsb_ReadPipe(Usb, PipeIn, Rx, (uint)Rx.Length, out got, IntPtr.Zero)) { }
            RxPos = RxLen = 0;
        }
    }

    // A message as the Switch takes it: header, text, data, a zero byte
    // when the whole is a multiple of 64 bytes, sent in pieces of 1 MiB from
    // the start, so that only the last one can be a short packet.
    void Send(uint seq, string text, Stream data, long dataSize, int timeoutMs)
    {
        byte[] line = Encoding.UTF8.GetBytes(text);
        long total = 16 + line.Length + dataSize;
        bool pad = total % 64 == 0;
        byte[] buf = new byte[Chunk];
        int fill = 0;
        SetTimeout(PipeOut, timeoutMs);
        Action flush = delegate
        {
            uint sent;
            if (!Native.WinUsb_WritePipe(Usb, PipeOut, buf, (uint)fill, out sent, IntPtr.Zero) || sent != fill)
                throw new LinkException("sending failed (error " + Marshal.GetLastWin32Error() + ")");
            fill = 0;
        };
        Action<byte[], int> put = delegate(byte[] src, int n)
        {
            int at = 0;
            while (at < n)
            {
                int k = Math.Min(n - at, Chunk - fill);
                Buffer.BlockCopy(src, at, buf, fill, k);
                fill += k;
                at += k;
                if (fill == Chunk)
                    flush();
            }
        };
        byte[] header = new byte[16];
        BitConverter.GetBytes(Magic).CopyTo(header, 0);
        BitConverter.GetBytes(seq).CopyTo(header, 4);
        BitConverter.GetBytes((uint)line.Length).CopyTo(header, 8);
        BitConverter.GetBytes((uint)dataSize).CopyTo(header, 12);
        put(header, 16);
        put(line, line.Length);
        long left = dataSize;
        while (left > 0)
        {
            int want = (int)Math.Min(left, Chunk - fill);
            int got = data.Read(buf, fill, want);
            if (got <= 0)
                throw new LinkException("the file ended early");
            fill += got;
            left -= got;
            if (fill == Chunk)
                flush();
        }
        if (pad)
            put(new byte[1], 1);
        if (fill > 0)
            flush();
    }

    void ReadExact(byte[] dst, int offset, int n, int timeoutMs)
    {
        while (n > 0)
        {
            if (RxPos == RxLen)
            {
                uint got;
                SetTimeout(PipeIn, timeoutMs);
                if (!Native.WinUsb_ReadPipe(Usb, PipeIn, Rx, (uint)Rx.Length, out got, IntPtr.Zero))
                {
                    int e = Marshal.GetLastWin32Error();
                    throw new LinkException(e == 121 ? "no answer in " + timeoutMs / 1000 + " s" : "receiving failed (error " + e + ")");
                }
                RxPos = 0;
                RxLen = (int)got;
                continue;
            }
            int k = Math.Min(n, RxLen - RxPos);
            Buffer.BlockCopy(Rx, RxPos, dst, offset, k);
            RxPos += k;
            offset += k;
            n -= k;
        }
    }

    // Sends a command and reads its answer (data into sink, or into
    // memory when sink is null).
    public string Call(string text, Stream data, long dataSize, int timeoutMs, Stream sink, out byte[] reply)
    {
        uint seq = ++Seq;
        Send(seq, text, data, dataSize, timeoutMs);
        byte[] header = new byte[16];
        for (;;)
        {
            ReadExact(header, 0, 16, timeoutMs);
            if (BitConverter.ToUInt32(header, 0) != Magic)
            {
                RxPos = RxLen; // out of step: this transfer goes
                continue;
            }
            uint got = BitConverter.ToUInt32(header, 4);
            int textLen = (int)BitConverter.ToUInt32(header, 8);
            long dataLen = BitConverter.ToUInt32(header, 12);
            byte[] line = new byte[textLen];
            ReadExact(line, 0, textLen, timeoutMs);
            bool mine = got == seq;
            MemoryStream memory = null;
            Stream outStream = mine ? (sink ?? (memory = new MemoryStream())) : null;
            byte[] piece = new byte[Chunk];
            long left = dataLen;
            while (left > 0)
            {
                int k = (int)Math.Min(left, Chunk);
                ReadExact(piece, 0, k, timeoutMs);
                if (outStream != null)
                    outStream.Write(piece, 0, k);
                left -= k;
            }
            if ((16 + textLen + dataLen) % 64 == 0)
                ReadExact(piece, 0, 1, timeoutMs);
            if (!mine)
                continue; // the answer to an earlier command that timed out here
            reply = memory != null ? memory.ToArray() : new byte[0];
            return Encoding.UTF8.GetString(line);
        }
    }

    public string Call(string text, int timeoutMs, out byte[] reply)
    {
        return Call(text, null, 0, timeoutMs, null, out reply);
    }
}

static class Program
{
    static string Cwd = Environment.CurrentDirectory;
    static string Root = ""; // the WSL root as Windows sees it: \\wsl.localhost\Distro\
    static int TimeoutOverride = 0;

    static string LocalPath(string p)
    {
        if (p.StartsWith("/mnt/") && p.Length >= 7 && p[6] == '/')
            return char.ToUpperInvariant(p[5]) + ":\\" + p.Substring(7).Replace('/', '\\');
        if (p.StartsWith("/") && Root != "")
            return Root.TrimEnd('\\') + "\\" + p.Substring(1).Replace('/', '\\');
        return Path.Combine(Cwd, p.Replace('/', '\\'));
    }

    static string Quote(string w)
    {
        return w.IndexOf(' ') >= 0 ? "\"" + w + "\"" : w;
    }

    static string Join(List<string> words, int from)
    {
        StringBuilder b = new StringBuilder();
        for (int i = from; i < words.Count; i++)
        {
            if (b.Length > 0)
                b.Append(' ');
            b.Append(Quote(words[i]));
        }
        return b.ToString();
    }

    static List<string> SplitLine(string line)
    {
        List<string> words = new List<string>();
        int i = 0;
        while (i < line.Length)
        {
            while (i < line.Length && line[i] == ' ')
                i++;
            if (i >= line.Length)
                break;
            StringBuilder w = new StringBuilder();
            if (line[i] == '"')
            {
                i++;
                while (i < line.Length && line[i] != '"')
                    w.Append(line[i++]);
                i++;
            }
            else
                while (i < line.Length && line[i] != ' ')
                    w.Append(line[i++]);
            words.Add(w.ToString());
        }
        return words;
    }

    static int TimeoutFor(List<string> w)
    {
        if (TimeoutOverride > 0)
            return TimeoutOverride * 1000;
        string c = w[0];
        int frames = 0;
        if (c == "wait" && w.Count > 1)
            int.TryParse(w[1], out frames);
        else if ((c == "ds" || c == "pad") && w.Count > 2)
            int.TryParse(w[2], out frames);
        else if ((c == "touch" || c == "panel") && w.Count > 3)
            int.TryParse(w[3], out frames);
        if (frames > 0)
            return frames * 1000 / 60 + 15000;
        if ((c == "play" || c == "autoplay") && w.Count > 2 && int.TryParse(w[2], out frames) && frames > 0)
            return frames * 1000 / 20 + 30000; // a heavy scene runs below 60 fps
        if (c == "load" || c == "firmware" || c == "savestate" || c == "loadstate" || c == "close")
            return 120000;
        return 30000;
    }

    static string Sha256Hex(string path)
    {
        using (FileStream f = System.IO.File.OpenRead(path))
        using (SHA256 sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(f)).Replace("-", "").ToLowerInvariant();
    }

    static void SavePng(byte[] rgba, int w, int h, string path)
    {
        using (Bitmap bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb))
        {
            BitmapData bits = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            byte[] row = new byte[w * 4];
            for (int y = 0; y < h; y++)
            {
                for (int x = 0; x < w; x++)
                {
                    int s = (y * w + x) * 4;
                    row[x * 4 + 0] = rgba[s + 2]; // B, G, R, A in memory
                    row[x * 4 + 1] = rgba[s + 1];
                    row[x * 4 + 2] = rgba[s + 0];
                    row[x * 4 + 3] = rgba[s + 3];
                }
                Marshal.Copy(row, 0, new IntPtr(bits.Scan0.ToInt64() + (long)y * bits.Stride), w * 4);
            }
            bmp.UnlockBits(bits);
            bmp.Save(path, ImageFormat.Png);
        }
    }

    static Link OpenOrThrow()
    {
        string why;
        Link link = Link.Open(out why);
        if (link == null)
            throw new LinkException(why);
        return link;
    }

    // Waits for the link to answer ping (after a restart: the device goes
    // away and comes back). Returns the answer.
    static string WaitReady(int seconds, bool mustGoAway)
    {
        DateTime deadline = DateTime.Now.AddSeconds(seconds);
        bool gone = !mustGoAway;
        while (DateTime.Now < deadline)
        {
            string why;
            Link link = Link.Open(out why);
            if (link == null)
                gone = true;
            else
            {
                try
                {
                    if (gone)
                    {
                        byte[] reply;
                        string text = link.Sync(3000) == null ? link.Call("ping", 3000, out reply) : "";
                        if (text.StartsWith("ok"))
                            return text;
                    }
                }
                catch (LinkException) { gone = true; }
                finally { link.Dispose(); }
            }
            Thread.Sleep(500);
        }
        throw new LinkException("the link did not come back in " + seconds + " s");
    }

    // Runs one command; prints its answer. False when it failed.
    static bool Run(ref Link link, List<string> w)
    {
        string c = w[0];
        if (c == "devices")
        {
            List<DeviceEntry> list = Link.FindDevices();
            if (list.Count == 0)
                Console.WriteLine("no device " + Link.HardwareId);
            foreach (DeviceEntry d in list)
                Console.WriteLine(Link.NameOf(d.Serial) + "\t" + d.Serial + "\t" + d.HardwareId + "\t" + d.Description + "\tdriver " + (d.Service == "" ? "none" : d.Service) +
                                  "\tinterfaces " + string.Join(",", d.InterfaceGuids.ToArray()));
            return list.Count > 0;
        }
        if (c == "sheet")
        {
            // PC side: several pictures in one, two to a row, each scaled to
            // WIDTH (default 960) with its name on it; for looking at many at once.
            if (w.Count < 3)
                throw new LinkException("sheet OUT.png [WIDTH[xCOLUMNS]] IN.png...");
            // WIDTH or WIDTHxCOLUMNS
            int first = 2, cell = 960, cols = 2;
            string[] dims = w[2].Split('x');
            if (int.TryParse(dims[0], out cell))
            {
                first = 3;
                if (dims.Length > 1) int.TryParse(dims[1], out cols);
            }
            else cell = 960;
            int count = w.Count - first;
            cols = Math.Max(1, Math.Min(cols, count));
            int rows = (count + cols - 1) / cols;
            List<Bitmap> pics = new List<Bitmap>();
            int cellH = 0;
            for (int i = first; i < w.Count; i++)
            {
                if (!System.IO.File.Exists(LocalPath(w[i])))
                    throw new LinkException("no file " + w[i]);
                Bitmap pic = new Bitmap(LocalPath(w[i]));
                pics.Add(pic);
                cellH = Math.Max(cellH, pic.Height * cell / pic.Width);
            }
            using (Bitmap sheet = new Bitmap(cell * cols, cellH * rows, PixelFormat.Format24bppRgb))
            using (Graphics g = Graphics.FromImage(sheet))
            using (Font font = new Font("Consolas", 11))
            {
                g.Clear(Color.FromArgb(40, 40, 40));
                g.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
                for (int i = 0; i < pics.Count; i++)
                {
                    int x = cell * (i % cols), y = cellH * (i / cols);
                    g.DrawImage(pics[i], x, y, cell, pics[i].Height * cell / pics[i].Width);
                    string name = Path.GetFileName(w[first + i]);
                    g.FillRectangle(Brushes.Black, x, y, name.Length * 9 + 6, 18);
                    g.DrawString(name, font, Brushes.Yellow, x + 2, y);
                    pics[i].Dispose();
                }
                sheet.Save(LocalPath(w[1]), ImageFormat.Png);
            }
            Console.WriteLine("ok sheet " + count + " -> " + w[1]);
            return true;
        }
        if (c == "waitready")
        {
            int s = 60;
            if (w.Count > 1)
                int.TryParse(w[1], out s);
            if (link != null)
            {
                link.Dispose();
                link = null;
            }
            Console.WriteLine(WaitReady(s, false));
            return true;
        }

        byte[] data;
        string text;
        int timeout = TimeoutFor(w);
        if (link == null)
        {
            link = OpenOrThrow();
            string why = link.Sync(TimeoutOverride > 0 ? timeout : 30000);
            if (why != null)
                throw new LinkException("the link does not answer (" + why + "): busy with an earlier command, or melonDS hangs");
        }

        if (c == "screen" || c == "display")
        {
            if (w.Count < 2)
                throw new LinkException("usage: " + c + " OUT.png");
            text = link.Call(c, timeout, out data);
            if (!text.StartsWith("ok"))
            {
                Console.WriteLine(text);
                return false;
            }
            string[] f = text.Split(' '); // ok screens W H rgba
            int width = int.Parse(f[2]), height = int.Parse(f[3]);
            if (c == "screen")
                height *= 2; // top above bottom
            string png = LocalPath(w[1]);
            SavePng(data, width, height, png);
            Console.WriteLine("ok " + c + " " + width + "x" + height + " -> " + w[1]);
            return true;
        }
        if (c == "record")
        {
            if (w.Count != 3 && w.Count != 7)
                throw new LinkException("usage: record OUT.rgb FRAMES [X Y W H]");
            string local = LocalPath(w[1]);
            using (FileStream f = new FileStream(local, FileMode.Create))
                text = link.Call("record " + Join(w, 2), null, 0, Math.Max(timeout, 180000), f, out data);
            if (!text.StartsWith("ok"))
                System.IO.File.Delete(local);
            Console.WriteLine(text.StartsWith("ok") ? text + " -> " + w[1] : text);
            return text.StartsWith("ok");
        }
        if (c == "get")
        {
            if (w.Count < 3)
                throw new LinkException("usage: get REMOTE LOCAL");
            string local = LocalPath(w[2]);
            string part = local + ".part";
            using (FileStream f = new FileStream(part, FileMode.Create))
                text = link.Call("get " + Quote(w[1]), null, 0, timeout, f, out data);
            if (!text.StartsWith("ok"))
            {
                System.IO.File.Delete(part);
                Console.WriteLine(text);
                return false;
            }
            if (System.IO.File.Exists(local))
                System.IO.File.Delete(local);
            System.IO.File.Move(part, local);
            Console.WriteLine(text + " bytes -> " + w[2]);
            return true;
        }
        if (c == "put" || c == "update")
        {
            if (w.Count < (c == "put" ? 3 : 2))
                throw new LinkException(c == "put" ? "usage: put LOCAL REMOTE" : "usage: update NRO [ROM]");
            string local = LocalPath(w[1]);
            string hash = Sha256Hex(local);
            using (FileStream f = System.IO.File.OpenRead(local))
                text = link.Call(c == "put" ? "put " + Quote(w[2]) : "update", f, f.Length, timeout, null, out data);
            Console.WriteLine(text);
            if (!text.StartsWith("ok"))
                return false;
            if (text.IndexOf(hash) < 0)
            {
                Console.WriteLine("error the hash on the Switch is not " + hash);
                return false;
            }
            if (c == "put")
                return true;
            // The new build starts, and must be the one sent.
            text = link.Call("restart" + (w.Count > 2 ? " " + Quote(w[2]) : ""), timeout, out data);
            Console.WriteLine(text);
            if (!text.StartsWith("ok"))
                return false;
            link.Dispose();
            link = null;
            string ping = WaitReady(90, true);
            Console.WriteLine(ping);
            if (ping.IndexOf("nro " + hash.Substring(0, 12)) < 0)
            {
                Console.WriteLine("error another build answers");
                return false;
            }
            return true;
        }
        if (c == "restart" || c == "quit")
        {
            text = link.Call(Join(w, 0), timeout, out data);
            Console.WriteLine(text);
            if (!text.StartsWith("ok"))
                return false;
            link.Dispose();
            link = null;
            if (c == "restart")
                Console.WriteLine(WaitReady(90, true));
            return true;
        }

        text = link.Call(Join(w, 0), timeout, out data);
        Console.WriteLine(text);
        if (data.Length > 0)
            Console.Write(Encoding.UTF8.GetString(data));
        return text.StartsWith("ok");
    }

    static int Main(string[] args)
    {
        Console.OutputEncoding = new UTF8Encoding(false);
        List<string> words = new List<string>(args);
        while (words.Count > 1 && words[0].StartsWith("--"))
        {
            if (words[0] == "--cwd") Cwd = words[1];
            else if (words[0] == "--root") Root = words[1];
            else if (words[0] == "--timeout") int.TryParse(words[1], out TimeoutOverride);
            else if (words[0] == "--device") Link.Wanted = Link.SerialOf(words[1]);
            else break;
            words.RemoveRange(0, 2);
        }
        if (words.Count == 0)
        {
            Console.WriteLine("usage: nx2link COMMAND [ARGS...] | script FILE (commands: tools/switch2-link.sh)");
            return 1;
        }
        Link link = null;
        try
        {
            if (words[0] == "script")
            {
                TextReader input = words.Count < 2 || words[1] == "-" ? Console.In : new StreamReader(LocalPath(words[1]));
                string line;
                int n = 0;
                while ((line = input.ReadLine()) != null)
                {
                    n++;
                    line = line.Trim();
                    if (line == "" || line.StartsWith("#"))
                        continue;
                    Console.WriteLine("> " + line);
                    if (!Run(ref link, SplitLine(line)))
                    {
                        Console.WriteLine("stopped at line " + n);
                        return 2;
                    }
                }
                return 0;
            }
            return Run(ref link, words) ? 0 : 2;
        }
        catch (LinkException e)
        {
            Console.WriteLine("error " + e.Message);
            return 1;
        }
        catch (IOException e)
        {
            Console.WriteLine("error " + e.Message);
            return 1;
        }
        finally
        {
            if (link != null)
                link.Dispose();
        }
    }
}
