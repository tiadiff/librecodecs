# When a player begins to be heard: the time from opening a file until something comes out of the sound card.
Add-Type -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

public static class Sound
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
    public static double Wait(Stopwatch watch, int limit)
    {
        IAudioMeterInformation meter = Open();
        while (watch.ElapsedMilliseconds < limit)
        {
            float peak;
            if (meter.GetPeakValue(out peak) == 0 && peak > 0.0005f) return watch.Elapsed.TotalMilliseconds;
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
    public static int Open(string id, string file, out uint process)
    {
        Guid itemId = new Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe");
        Guid arrayId = new Guid("b63ea76d-1f85-456f-a19c-48159efa858b");
        IntPtr item, items;
        process = 0;
        int status = SHCreateItemFromParsingName(file, IntPtr.Zero, ref itemId, out item);
        if (status < 0) return status;
        status = SHCreateShellItemArrayFromShellItem(item, ref arrayId, out items);
        if (status < 0) return status;
        return ((IApplicationActivationManager)new ApplicationActivationManager()).ActivateForFile(id, items, "open", out process);
    }
}
'@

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
function Measure-Start([string]$player, [string]$file, [int]$limit = 15000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    if ($player -eq 'wmplayer') {
        Start-Process 'C:\Program Files\Windows Media Player\wmplayer.exe' "`"$file`""
    } else {
        $process = [uint32]0
        if ([App]::Open($player, $file, [ref]$process) -lt 0) { return -2 }
    }
    [int][Sound]::Wait($watch, $limit)
}
