# The PC side of the Switch 2 network probe (phase 0 of the wireless plan,
# src/frontend/switch2/NetProbe.cpp). Echoes the probe's UDP packets on port
# 7063 back to the console, and every 500 ms broadcasts "NX2P BCAST L" to
# 255.255.255.255 and "NX2P BCAST D" to each subnet's broadcast address, so
# that the console can test broadcasts both ways and round trips. Prints
# what it hears. Run it in Windows, not in WSL (WSL2 sits behind NAT and
# gets no broadcasts):
#
#   powershell -ExecutionPolicy Bypass -File net-echo.ps1 [-Minutes 15] [-Port 7063]
#
# Windows Firewall must let UDP 7063 in (an allow rule for the port, or
# "Allow" when Windows asks about PowerShell). melonDS with LAN must not run
# at the same time: it uses port 7063 too.
param([double]$Minutes = 15, [int]$Port = 7063)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

# Compiled, so that the echo adds next to nothing to the round trips.
Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;

public static class NetEcho
{
    static string Kind(byte[] b, int n)
    {
        if (n >= 16 && Encoding.ASCII.GetString(b, 0, 7) == "NX2PING")
        {
            uint k = BitConverter.ToUInt32(b, 12);
            return k == 0 ? "ping (single)" : k == 1 ? "ping (stream)" : k == 2 ? "ping (keepalive)" : "ping";
        }
        if (n >= 12 && Encoding.ASCII.GetString(b, 0, 11) == "NX2P HELLO ")
        {
            char c = (char)b[11];
            return c == 'L' ? "hello to 255.255.255.255" : c == 'D' ? "hello to the subnet" : "hello (unicast)";
        }
        return null;
    }

    public static void Run(int port, double minutes, string[] own, string[] subnets)
    {
        var ownSet = new HashSet<string>(own);
        var sock = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
        // Without this, an ICMP "port unreachable" makes the next receive throw.
        sock.IOControl(unchecked((int)0x9800000C), new byte[] { 0, 0, 0, 0 }, null);
        sock.EnableBroadcast = true;
        sock.Bind(new IPEndPoint(IPAddress.Any, port));

        byte[] buf = new byte[2048];
        byte[] bcastL = Encoding.ASCII.GetBytes("NX2P BCAST L");
        byte[] bcastD = Encoding.ASCII.GetBytes("NX2P BCAST D");
        var seen = new HashSet<string>();
        var counts = new SortedDictionary<string, long>();
        long echoed = 0, reported = 0, others = 0;
        var sendErrors = new HashSet<string>();
        var clock = Stopwatch.StartNew();
        long end = (long)(minutes * 60000), nextBcast = 0, nextReport = 10000;
        EndPoint from = new IPEndPoint(IPAddress.Any, 0);

        Console.WriteLine("listening on UDP {0} for {1} min; broadcasting to 255.255.255.255 and {2}", port, minutes,
                          subnets.Length > 0 ? string.Join(", ", subnets) : "no subnet");
        while (clock.ElapsedMilliseconds < end)
        {
            long now = clock.ElapsedMilliseconds;
            if (now >= nextBcast)
            {
                nextBcast = now + 500;
                var targets = new List<KeyValuePair<string, byte[]>>();
                targets.Add(new KeyValuePair<string, byte[]>("255.255.255.255", bcastL));
                foreach (string s in subnets)
                    targets.Add(new KeyValuePair<string, byte[]>(s, bcastD));
                foreach (var t in targets)
                {
                    try { sock.SendTo(t.Value, new IPEndPoint(IPAddress.Parse(t.Key), port)); }
                    catch (SocketException e)
                    {
                        if (sendErrors.Add(t.Key))
                            Console.WriteLine("broadcast to {0} failed: {1}", t.Key, e.Message);
                    }
                }
            }
            if (sock.Poll(20000, SelectMode.SelectRead))
            {
                while (sock.Available > 0)
                {
                    int n;
                    try { n = sock.ReceiveFrom(buf, ref from); }
                    catch (SocketException) { break; }
                    string src = ((IPEndPoint)from).Address.ToString();
                    if (ownSet.Contains(src))
                        continue; // our own broadcasts
                    string kind = Kind(buf, n);
                    if (kind == null)
                    {
                        others++;
                        continue; // not the probe's (melonDS's own discovery, for one): not echoed
                    }
                    sock.SendTo(buf, n, SocketFlags.None, from);
                    echoed++;
                    string key = src + "  " + kind;
                    long c;
                    counts[key] = counts.TryGetValue(key, out c) ? c + 1 : 1;
                    if (seen.Add(key))
                        Console.WriteLine("{0,7:F1} s  first {1} from {2}", now / 1000.0, kind, src);
                }
            }
            if (now >= nextReport)
            {
                nextReport = now + 10000;
                if (echoed != reported)
                {
                    Console.WriteLine("{0,7:F1} s  echoed {1} (+{2}), other packets {3}", now / 1000.0, echoed,
                                      echoed - reported, others);
                    reported = echoed;
                }
            }
        }
        Console.WriteLine("done: echoed {0}, other packets {1}", echoed, others);
        foreach (var kv in counts)
            Console.WriteLine("  {0}: {1}", kv.Key, kv.Value);
        sock.Close();
    }
}
'@

# The PC's IPv4 addresses (left out of the echo: our own broadcasts come
# back) and the broadcast address of each subnet.
function SubnetBroadcast([string]$address, [int]$prefix) {
    $b = [Net.IPAddress]::Parse($address).GetAddressBytes()
    for ($i = 0; $i -lt 4; $i++) {
        $bits = [Math]::Max(0, [Math]::Min(8, $prefix - 8 * $i))
        $mask = (0xFF -shl (8 - $bits)) -band 0xFF
        $b[$i] = $b[$i] -bor ((-bnot $mask) -band 0xFF)
    }
    return ([Net.IPAddress]::new($b)).ToString()
}

$own = @()
$subnets = @()
foreach ($a in Get-NetIPAddress -AddressFamily IPv4 | Where-Object { $_.AddressState -eq 'Preferred' }) {
    $own += $a.IPAddress
    if ($a.IPAddress -like '127.*' -or $a.PrefixLength -ge 31) { continue }
    $conn = Get-NetConnectionProfile -InterfaceIndex $a.InterfaceIndex -ErrorAction SilentlyContinue
    $adapter = Get-NetAdapter -InterfaceIndex $a.InterfaceIndex -ErrorAction SilentlyContinue
    $category = if ($conn) { $conn.NetworkCategory } else { 'no profile' }
    $media = if ($adapter) { $adapter.MediaType } else { '?' }
    "{0,-15} /{1}  {2}  ({3}, {4})" -f $a.IPAddress, $a.PrefixLength, $a.InterfaceAlias, $category, $media
    $subnets += SubnetBroadcast $a.IPAddress $a.PrefixLength
}

[NetEcho]::Run($Port, $Minutes, $own, ($subnets | Select-Object -Unique))
