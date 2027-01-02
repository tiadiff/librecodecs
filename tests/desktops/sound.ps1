# When a player begins to be heard: the time from opening a file until something comes out of the sound card.
$definitions = @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

// Store launches only. All phase boundaries are cumulative readings of the original
// stopwatch. UTC and the CPU counters are context, never clocks for the gate.
public sealed class LaunchTrace
{
    public long Origin100ns;
    public double AlignmentMs;
    public Sound.Observation Witness;
    public string File, StartedUtc;
    public int Trial, HResult, Total, Polls, MeterErrors;
    public long CallAt = -1, ReturnAt = -1, MeterAt = -1, EndAt = -1, MaxPollGap;
    public uint PlayerId;
    public double? BusyToReturn, BusyAfter, PlayerCpuMs, PlayerCreatedMs;

    [DllImport("kernel32.dll")]
    static extern bool GetSystemTimes(out long idle, out long kernel, out long user);
    long idle, all;
    bool valid;
    DateTime start;

    // Kernel time includes idle. These totals cover the whole disposable guest, not one process.
    double? Busy()
    {
        long nextIdle, kernel, user;
        bool ok = GetSystemTimes(out nextIdle, out kernel, out user);
        long nextAll = kernel + user;
        double? result = null;
        if (ok && valid && nextAll > all && nextIdle >= idle && nextIdle - idle <= nextAll - all)
            result = Math.Round(100.0 * (1.0 - (double)(nextIdle - idle) / (nextAll - all)), 1);
        idle = nextIdle;
        all = nextAll;
        valid = ok;
        return result;
    }

    public LaunchTrace(string file, int trial)
    {
        File = file;
        Trial = trial;
    }

    public void Begin()
    {
        Busy();
        start = DateTime.UtcNow;
    }

    public void Returned(Stopwatch watch, int status, uint process)
    {
        ReturnAt = watch.ElapsedMilliseconds;
        BusyToReturn = Busy();
        HResult = status;
        PlayerId = process;
    }

    // Sample only the PID returned by Windows and only AFTER recording the result.
    // A process can exit or be inaccessible. Its lifetime CPU is not elapsed load time.
    public void Finish(Stopwatch watch, int total)
    {
        EndAt = watch.ElapsedMilliseconds;
        BusyAfter = Busy();
        // Bracket a stopwatch reading *after* the official total. Relate its origin to
        // the same performance counter used by WASAPI, not the guest's wall clock.
        long left = Stopwatch.GetTimestamp();
        long elapsed = watch.ElapsedTicks;
        long right = Stopwatch.GetTimestamp();
        Origin100ns = (long)Math.Round(((left - elapsed) + (right - left) * 0.5) * 10000000.0 / Stopwatch.Frequency);
        AlignmentMs = (right - left) * 1000.0 / Stopwatch.Frequency;
        StartedUtc = start.ToString("o");
        Total = total;
        if (PlayerId == 0) return;
        try {
            using (Process player = Process.GetProcessById((int)PlayerId)) {
                PlayerCreatedMs = Math.Round((player.StartTime.ToUniversalTime() - start).TotalMilliseconds, 1);
                PlayerCpuMs = Math.Round(player.TotalProcessorTime.TotalMilliseconds, 1);
            }
        } catch (ArgumentException) { }
          catch (InvalidOperationException) { }
          catch (System.ComponentModel.Win32Exception) { }
    }
}

public static partial class Sound
{
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class DeviceEnumerator { }

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDeviceEnumerator
    {
        [PreserveSig] int EnumAudioEndpoints(int flow, int mask, out IntPtr devices);
        [PreserveSig] int GetDefaultAudioEndpoint(int flow, int role, out IMMDevice device);
    }

    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDevice
    {
        [PreserveSig] int Activate(ref Guid id, int context, IntPtr parameters, [MarshalAs(UnmanagedType.IUnknown)] out object result);
    }

    [ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioMeterInformation { [PreserveSig] int GetPeakValue(out float peak); }

    static IAudioMeterInformation Open()
    {
        IMMDevice device;
        int status = ((IMMDeviceEnumerator)new DeviceEnumerator()).GetDefaultAudioEndpoint(0, 1, out device);
        if (status != 0) throw new Exception("No sound card: 0x" + status.ToString("X8"));
        Guid id = typeof(IAudioMeterInformation).GUID;
        object meter;
        Marshal.ThrowExceptionForHR(device.Activate(ref id, 1, IntPtr.Zero, out meter));
        return (IAudioMeterInformation)meter;
    }

    public static float Peak() { float peak; Open().GetPeakValue(out peak); return peak; }

    // Milliseconds until there is sound, or -1.
    public static double Wait(Stopwatch watch, int limit, LaunchTrace trace)
    {
        IAudioMeterInformation meter = Open();
        long previous = watch.ElapsedMilliseconds;
        if (trace != null) trace.MeterAt = previous;
        while (watch.ElapsedMilliseconds < limit)
        {
            float peak;
            int result = meter.GetPeakValue(out peak);
            double now = watch.Elapsed.TotalMilliseconds;
            if (trace != null) {
                trace.MaxPollGap = Math.Max(trace.MaxPollGap, (long)now - previous);
                previous = (long)now;
                trace.Polls++;
                if (result != 0) trace.MeterErrors++;
            }
            if (result == 0 && peak > 0.0005f) return now;
            Thread.Sleep(4);
        }
        return -1;
    }
}

public static class App
{
    [ComImport, Guid("45BA127D-10A8-46EA-8AB7-56EA9078943C")] class ApplicationActivationManager { }

    [ComImport, Guid("2e941141-7f97-4756-ba1d-9decde894a3d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IApplicationActivationManager
    {
        [PreserveSig] int ActivateApplication([MarshalAs(UnmanagedType.LPWStr)] string id, [MarshalAs(UnmanagedType.LPWStr)] string arguments, int options, out uint process);
        [PreserveSig] int ActivateForFile([MarshalAs(UnmanagedType.LPWStr)] string id, IntPtr items, [MarshalAs(UnmanagedType.LPWStr)] string verb, out uint process);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHCreateItemFromParsingName(string path, IntPtr context, ref Guid id, out IntPtr item);
    [DllImport("shell32.dll")]
    static extern int SHCreateShellItemArrayFromShellItem(IntPtr item, ref Guid id, out IntPtr items);

    // Lets an app from the Store open a file, whatever program belongs to its type.
    public static int Open(string id, string file, out uint process, Stopwatch watch, LaunchTrace trace)
    {
        Guid itemId = new Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe");
        Guid arrayId = new Guid("b63ea76d-1f85-456f-a19c-48159efa858b");
        IntPtr item, items;
        process = 0;
        int status = SHCreateItemFromParsingName(file, IntPtr.Zero, ref itemId, out item);
        if (status >= 0) {
            status = SHCreateShellItemArrayFromShellItem(item, ref arrayId, out items);
            if (status >= 0) {
                var manager = (IApplicationActivationManager)new ApplicationActivationManager();
                if (trace != null) trace.CallAt = watch.ElapsedMilliseconds;
                status = manager.ActivateForFile(id, items, "open", out process);
            }
        }
        if (trace != null) trace.Returned(watch, status, process);
        return status;
    }
}
'@
Add-Type -TypeDefinition ($definitions + "`n" + [IO.File]::ReadAllText('C:\Check\observation.cs'))

$players = 'wmplayer', 'Video.UI', 'Music.UI', 'Microsoft.Media.Player', 'setup_wm'

# The player for films that this Windows has from the Store.
$build = [int](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuild
$storePlayer = if ($build -lt 22000) { 'Microsoft.ZuneVideo_8wekyb3d8bbwe!Microsoft.ZuneVideo' } else { 'Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic' }

function Stop-Players {
    Get-Process $players -ErrorAction Ignore | Stop-Process -Force -ErrorAction SilentlyContinue
    $limit = (Get-Date).AddSeconds(10)
    while ([Sound]::Peak() -gt 0.0005 -and (Get-Date) -lt $limit) { Start-Sleep -Milliseconds 100 }
    Start-Sleep -Milliseconds 800
}

# Milliseconds until a file is heard; -1 if it is not, and -2 if the player refuses it.
function Measure-Start([string]$player, [string]$file, [int]$limit = 15000, [LaunchTrace]$trace = $null) {
    if ($trace) { $trace.Begin() }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    if ($player -eq 'wmplayer') {
        Start-Process 'C:\Program Files\Windows Media Player\wmplayer.exe' "`"$file`""
    } else {
        $process = [uint32]0
        if ([App]::Open($player, $file, [ref]$process, $watch, $trace) -lt 0) {
            if ($trace) { $trace.Finish($watch, -2) }
            return -2
        }
    }
    $total = [int][Sound]::Wait($watch, $limit, $trace)
    if ($trace) { $trace.Finish($watch, $total) }
    $total
}
