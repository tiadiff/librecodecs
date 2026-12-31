# What Explorer and the registry say, for the steps in the virtual machine. Loading this changes nothing.
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32;

public static class Look
{
    [StructLayout(LayoutKind.Sequential)]
    struct Extent { public int Width; public int Height; }

    [ComImport, Guid("bcc18b79-ba16-442f-80c4-8a59c30c463b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellItemImageFactory
    {
        [PreserveSig] int GetImage(Extent size, int flags, out IntPtr bitmap);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHCreateItemFromParsingName(string path, IntPtr context, ref Guid id,
                                                  [MarshalAs(UnmanagedType.Interface)] out IShellItemImageFactory item);

    [StructLayout(LayoutKind.Sequential)]
    struct Header
    {
        public int Size; public int Width; public int Height; public short Planes; public short Bits; public int Compression;
        public int SizeImage; public int X; public int Y; public int Used; public int Important;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BitmapInfo { public int Type; public int Width; public int Height; public int Stride; public short Planes; public short Bits; public IntPtr Data; }

    [DllImport("gdi32.dll")] static extern int GetObjectW(IntPtr handle, int size, out BitmapInfo info);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr handle);
    [DllImport("gdi32.dll")] static extern int GetDIBits(IntPtr dc, IntPtr bitmap, int first, int count, byte[] bits, ref Header header, int usage);
    [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr window);
    [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr window, IntPtr dc);

    [DllImport("shlwapi.dll", CharSet = CharSet.Unicode)]
    static extern int AssocQueryStringW(int flags, int kind, string name, string extra, StringBuilder text, ref int length);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeoutW(IntPtr window, int message, IntPtr w, IntPtr l, int flags, int timeout, out IntPtr result);

    public const int OnlyThumbnail = 0x8;
    public const int OnlyIfKnown = 0x10;

    // The result of Explorer for a file, and the picture on white paper as a PNG if there is a name for it. Its size is
    // in LastSize.
    public static string LastSize = "";
    public static int Thumbnail(string path, int size, int flags, string picture)
    {
        LastSize = "";
        IShellItemImageFactory item;
        Guid id = typeof(IShellItemImageFactory).GUID;
        int status = SHCreateItemFromParsingName(path, IntPtr.Zero, ref id, out item);
        if (status < 0) return status;
        IntPtr bitmap = IntPtr.Zero;
        try
        {
            Extent extent; extent.Width = size; extent.Height = size;
            status = item.GetImage(extent, flags, out bitmap);
            if (status < 0 || bitmap == IntPtr.Zero) return status;
            BitmapInfo info;
            GetObjectW(bitmap, Marshal.SizeOf(typeof(BitmapInfo)), out info);
            LastSize = info.Width + "x" + Math.Abs(info.Height);
            if (!string.IsNullOrEmpty(picture)) Save(bitmap, info.Width, Math.Abs(info.Height), picture);
            return status;
        }
        finally
        {
            if (bitmap != IntPtr.Zero) DeleteObject(bitmap);
            Marshal.ReleaseComObject(item);
        }
    }

    static void Save(IntPtr bitmap, int width, int height, string file)
    {
        Header header = new Header();
        header.Size = Marshal.SizeOf(typeof(Header));
        header.Width = width; header.Height = -height; header.Planes = 1; header.Bits = 32;
        byte[] pixels = new byte[width * height * 4];
        IntPtr dc = GetDC(IntPtr.Zero);
        GetDIBits(dc, bitmap, 0, height, pixels, ref header, 0);
        ReleaseDC(IntPtr.Zero, dc);
        bool hasAlpha = false;
        for (int i = 3; i < pixels.Length; i += 4) if (pixels[i] != 0) { hasAlpha = true; break; }
        for (int i = 0; i < pixels.Length; i += 4)
        {
            int white = hasAlpha ? 255 - pixels[i + 3] : 0;
            for (int c = 0; c < 3; ++c) pixels[i + c] = (byte)Math.Min(255, pixels[i + c] + white);
            pixels[i + 3] = 255;
        }
        using (Bitmap result = new Bitmap(width, height, PixelFormat.Format32bppArgb))
        {
            BitmapData data = result.LockBits(new Rectangle(0, 0, width, height), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            Marshal.Copy(pixels, 0, data.Scan0, pixels.Length);
            result.UnlockBits(data);
            result.Save(file, ImageFormat.Png);
        }
    }

    // 1: command, 2: program, 4: its name, 16: shell extension for the interface in extra, 20: kind of file, 21: app.
    // Empty when nobody is responsible, instead of the question which program should open the file.
    public static string Association(string extension, int kind, string extra)
    {
        const int IgnoreUnknown = 0x400;
        int length = 2048;
        StringBuilder text = new StringBuilder(length);
        int status = AssocQueryStringW(IgnoreUnknown, kind, extension, extra, text, ref length);
        return status == 0 ? text.ToString() : "";
    }

    // How long a window takes to answer, in milliseconds, or -1 if it does not within the limit.
    public static double Ping(IntPtr window, int limit)
    {
        System.Diagnostics.Stopwatch watch = System.Diagnostics.Stopwatch.StartNew();
        IntPtr result;
        IntPtr answer = SendMessageTimeoutW(window, 0, IntPtr.Zero, IntPtr.Zero, 0x2, limit, out result);
        return answer == IntPtr.Zero ? -1 : watch.Elapsed.TotalMilliseconds;
    }

    // Every key and value below some keys, one per line and packed. The keys begin with HKLM or HKCU.
    public static int Dump(string file, string[] roots)
    {
        int count = 0;
        using (FileStream output = File.Create(file))
        using (GZipStream packed = new GZipStream(output, CompressionLevel.Fastest))
        using (StreamWriter writer = new StreamWriter(packed, new UTF8Encoding(false)))
        {
            foreach (string root in roots)
            {
                RegistryKey hive = RegistryKey.OpenBaseKey(root.StartsWith("HKCU") ? RegistryHive.CurrentUser : RegistryHive.LocalMachine, RegistryView.Registry64);
                RegistryKey key = null;
                try { key = hive.OpenSubKey(root.Substring(5)); } catch (Exception) { writer.WriteLine(root + "\t!\tdenied\t"); }
                if (key != null) count += Dump(writer, root, key);
            }
        }
        return count;
    }

    static string Clean(string text) { return text.Replace("\\", "\\\\").Replace("\t", "\\t").Replace("\r", "\\r").Replace("\n", "\\n").Replace("\0", "\\0"); }

    static int Dump(StreamWriter writer, string path, RegistryKey key)
    {
        int count = 1;
        using (key)
        {
            string[] names = key.GetValueNames();
            Array.Sort(names, StringComparer.OrdinalIgnoreCase);
            writer.WriteLine(path + "\t\t\t");
            foreach (string name in names)
            {
                object value; RegistryValueKind kind;
                try { value = key.GetValue(name, null, RegistryValueOptions.DoNotExpandEnvironmentNames); kind = key.GetValueKind(name); }
                catch (Exception) { continue; }
                string text;
                byte[] bytes = value as byte[];
                string[] list = value as string[];
                if (bytes != null) text = BitConverter.ToString(bytes, 0, Math.Min(bytes.Length, 256)).Replace("-", "") + (bytes.Length > 256 ? "..." + bytes.Length : "");
                else if (list != null) text = string.Join("|", list);
                else text = value == null ? "" : value.ToString();
                writer.WriteLine(path + "\t" + (name.Length == 0 ? "(default)" : Clean(name)) + "\t" + kind + "\t" + Clean(text));
                ++count;
            }
            string[] children = key.GetSubKeyNames();
            Array.Sort(children, StringComparer.OrdinalIgnoreCase);
            foreach (string child in children)
            {
                RegistryKey next = null;
                try { next = key.OpenSubKey(child); }
                catch (Exception) { writer.WriteLine(path + "\\" + child + "\t!\tdenied\t"); }
                if (next != null) count += Dump(writer, path + "\\" + child, next);
            }
        }
        return count;
    }
}
'@

$thumbnailInterface = '{E357FCCD-A995-4576-B01F-234630154E96}'
$oldThumbnailInterface = '{BB2E617C-0920-11D1-9A0B-00C04FC2D6C1}'
$ourThumbnails = '{BC2ADA92-E683-4E61-A4C1-84D25B4B6587}'

# Everything where programs say which files are theirs, for all users and for this one, for 64 and for 32 bits.
$registryPlaces = @(
    'HKLM\SOFTWARE\Classes'
    'HKLM\SOFTWARE\Microsoft\Windows Media Foundation'
    'HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows Media Foundation'
    'HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem'
    'HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\PropertySystem'
    'HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap'
    'HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Explorer\KindMap'
    'HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall'
    'HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Schedule\TaskCache\Tree'
    'HKLM\SOFTWARE\RegisteredApplications'
    'HKLM\SOFTWARE\LibreCodecs'
    'HKLM\SOFTWARE\WOW6432Node\LibreCodecs'
    'HKCU\Software\Classes'
    'HKCU\Software\Microsoft\Windows Media Foundation'
    'HKCU\Software\WOW6432Node\Microsoft\Windows Media Foundation'
    'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts'
    'HKCU\Software\Microsoft\Windows\CurrentVersion\ApplicationAssociationToasts'
    'HKCU\Software\LibreCodecs'
)

# What happens with files of every type that Windows knows: the program for a double click, and who makes thumbnails.
function Get-Associations {
    # Also those that nobody has entered at the moment, so that all lists have the same types.
    $extensions = @([Microsoft.Win32.Registry]::ClassesRoot.GetSubKeyNames() | Where-Object { $_ -like '.*' })
    if (Test-Path 'C:\Check\extensions.txt') { $extensions += Get-Content 'C:\Check\extensions.txt' }
    $extensions = $extensions | ForEach-Object { $_.ToLowerInvariant() } | Sort-Object -Unique
    foreach ($extension in $extensions) {
        [pscustomobject]@{
            Extension = $extension
            Kind = [Look]::Association($extension, 20, $null)
            Program = [Look]::Association($extension, 1, $null)
            Name = [Look]::Association($extension, 4, $null)
            App = [Look]::Association($extension, 21, $null)
            Thumbnails = [Look]::Association($extension, 16, $thumbnailInterface)
            OldThumbnails = [Look]::Association($extension, 16, $oldThumbnailInterface)
        }
    }
}
