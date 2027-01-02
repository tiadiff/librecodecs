// Only for the throwaway Windows desktop. Observe its render endpoint, never an input device.
// No audio is saved. Keep peak timestamps and the duration of 440 Hz packets of the synthetic fixtures.
public static partial class Sound
{
    [ComImport, Guid("1CB9AD4C-DBFA-4C32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioClient
    {
        [PreserveSig] int Initialize(int shared, uint flags, long buffer, long period, IntPtr format, IntPtr session);
        [PreserveSig] int GetBufferSize(out uint frames);
        [PreserveSig] int GetStreamLatency(out long latency);
        [PreserveSig] int GetCurrentPadding(out uint frames);
        [PreserveSig] int IsFormatSupported(int mode, IntPtr format, out IntPtr closest);
        [PreserveSig] int GetMixFormat(out IntPtr format);
        [PreserveSig] int GetDevicePeriod(out long usual, out long minimum);
        [PreserveSig] int Start();
        [PreserveSig] int Stop();
        [PreserveSig] int Reset();
        [PreserveSig] int SetEventHandle(IntPtr handle);
        [PreserveSig] int GetService(ref Guid id, [MarshalAs(UnmanagedType.IUnknown)] out object service);
    }

    [ComImport, Guid("C8ADBD64-E71E-48A0-A4DE-185C395CD317"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioCaptureClient
    {
        [PreserveSig] int GetBuffer(out IntPtr data, out uint frames, out uint flags, out ulong position, out ulong qpc);
        [PreserveSig] int ReleaseBuffer(uint frames);
        [PreserveSig] int GetNextPacketSize(out uint frames);
    }

    public class Observation
    {
        public string Error;
        public int Rate, Channels, Bits, Polls, Errors, PrePolls, PreActive, Packets, Discontinuities, TimestampErrors;
        public double MeterMs = -1, LastQuietMs = -1, MaxGapMs, ToneMs = -1, ToneSpanMs, ToneEndMs = -1;
        public int Workers;
        public bool LoadCovered;
    }

    struct Reading
    {
        public long Time;
        public int Signal;
    }

    struct Packet
    {
        public long Time;
        public ulong Position;
        public uint Frames, Flags;
        public bool Tone;
    }

    static readonly System.Collections.Generic.List<Reading> peaks = new System.Collections.Generic.List<Reading>();
    static readonly System.Collections.Generic.List<Packet> packets = new System.Collections.Generic.List<Packet>();
    static readonly ManualResetEvent ready = new ManualResetEvent(false);
    static volatile bool running;
    static Thread listener;
    static string failure;
    static int rate, channels, bits;
    static long loadEnd;
    static Thread[] workers = new Thread[0];

    static long Now()
    {
        return (long)Math.Round(Stopwatch.GetTimestamp() * 10000000.0 / Stopwatch.Frequency);
    }

    // Goertzel power in the left render channel, normalized by total energy. The original
    // meter threshold is not replaced with a tone threshold. This is a separate witness.
    public static bool Has440(float[] data, int frames, int stride, int hz)
    {
        if (frames * 200 < hz) return false;
        double coeff = 2.0 * Math.Cos(2.0 * Math.PI * 440 / hz);
        double a = 0, b = 0, energy = 0, peak = 0;
        for (int i = 0; i < frames; i++) {
            double x = data[i * stride];
            energy += x * x;
            peak = Math.Max(peak, Math.Abs(x));
            double y = x + coeff * a - b;
            b = a;
            a = y;
        }
        return peak > 0.0005 && 2.0 * (a * a + b * b - coeff * a * b) >= 0.70 * frames * energy;
    }

    static void Listen()
    {
        IAudioClient client = null;
        bool started = false;
        try {
            IAudioMeterInformation meter = Open();
            IMMDevice device;
            Marshal.ThrowExceptionForHR(((IMMDeviceEnumerator)new DeviceEnumerator()).GetDefaultAudioEndpoint(0, 1, out device));
            Guid id = typeof(IAudioClient).GUID;
            object service;
            Marshal.ThrowExceptionForHR(device.Activate(ref id, 1, IntPtr.Zero, out service));
            client = (IAudioClient)service;
            IntPtr format;
            Marshal.ThrowExceptionForHR(client.GetMixFormat(out format));
            try {
                int kind = (ushort)Marshal.ReadInt16(format, 0);
                if (kind == 0xfffe) kind = Marshal.ReadInt32(format, 24);
                rate = Marshal.ReadInt32(format, 4);
                channels = Marshal.ReadInt16(format, 2);
                bits = Marshal.ReadInt16(format, 14);
                if (!((kind == 3 && bits == 32) || (kind == 1 && bits == 16)) || rate < 8000 || channels < 1)
                    throw new InvalidOperationException("Unexpected virtual output format");
                // Shared-mode loopback. Extra capacity lets us inspect the packet timestamps even if polling stalls.
                Marshal.ThrowExceptionForHR(client.Initialize(0, 0x00020000, 20000000L, 0, format, IntPtr.Zero));
            } finally {
                Marshal.FreeCoTaskMem(format);
            }
            id = typeof(IAudioCaptureClient).GUID;
            Marshal.ThrowExceptionForHR(client.GetService(ref id, out service));
            IAudioCaptureClient capture = (IAudioCaptureClient)service;
            float[] samples = new float[channels * rate / 10];
            short[] pcm = new short[samples.Length];
            Marshal.ThrowExceptionForHR(client.Start());
            started = true;
            ready.Set();
            while (running) {
                float value;
                int result = meter.GetPeakValue(out value);
                peaks.Add(new Reading {Time = Now(), Signal = result == 0 ? (value > 0.0005f ? 1 : 0) : -1});
                while (running) {
                    uint frames, flags;
                    Marshal.ThrowExceptionForHR(capture.GetNextPacketSize(out frames));
                    if (frames == 0) break;
                    IntPtr data;
                    ulong position, qpc;
                    Marshal.ThrowExceptionForHR(capture.GetBuffer(out data, out frames, out flags, out position, out qpc));
                    if (frames == 0) break;
                    try {
                        int length = (int)frames * channels;
                        bool tone = false;
                        if ((flags & 2) == 0 && data != IntPtr.Zero) {
                            if (samples.Length < length) {
                                samples = new float[length];
                                pcm = new short[length];
                            }
                            if (bits == 32) Marshal.Copy(data, samples, 0, length);
                            else {
                                Marshal.Copy(data, pcm, 0, length);
                                for (int i = 0; i < length; i++) samples[i] = pcm[i] / 32768.0f;
                            }
                            tone = Has440(samples, (int)frames, channels, rate);
                        }
                        packets.Add(new Packet {Time = (long)qpc, Position = position, Frames = frames, Flags = flags, Tone = tone});
                    } finally {
                        Marshal.ThrowExceptionForHR(capture.ReleaseBuffer(frames));
                    }
                }
                Thread.Sleep(4);
            }
        } catch (Exception e) {
            failure = e.GetType().Name + ": " + e.Message;
        } finally {
            ready.Set();
            if (started) client.Stop();
        }
    }

    // Optional, fixed-duration synthetic DSP workload only in the separate stress series.
    // Normal priority, no disk or network traffic. Stop with the series or after 90 s, whichever comes first.
    static void BackgroundAnalysis()
    {
        float[] tone = new float[480];
        for (int i = 0; i < tone.Length; i++) tone[i] = (float)Math.Sin(2 * Math.PI * 440 * i / 48000);
        while (running && Now() < loadEnd) {
            for (int i = 0; i < 64; i++) Has440(tone, 480, 1, 48000);
            Thread.Yield();
        }
    }

    static void RequireTestMachine()
    {
        if (Environment.MachineName != "DESKTOP" || Environment.UserName != "Tester" ||
            !System.IO.File.Exists(@"C:\Check\sounds\tone.flac")) throw new InvalidOperationException("Not a test VM");
    }

    public static void StartObserver()
    {
        RequireTestMachine();
        running = true;
        listener = new Thread(Listen);
        listener.IsBackground = true;
        listener.SetApartmentState(ApartmentState.MTA);
        listener.Start();
        if (!ready.WaitOne(15000)) throw new TimeoutException("Virtual audio observer not ready");
    }

    public static void StartAnalysis()
    {
        RequireTestMachine();
        if (!running || workers.Length != 0) throw new InvalidOperationException("Expected one observed Store series");
        workers = new Thread[Math.Min(8, 2 * Environment.ProcessorCount)];
        loadEnd = Now() + 900000000L;
        for (int i = 0; i < workers.Length; i++) {
            workers[i] = new Thread(BackgroundAnalysis);
            workers[i].IsBackground = true;
            workers[i].Start();
        }
    }

    public static void StopObserver()
    {
        running = false;
        if (!listener.Join(10000)) throw new TimeoutException("Virtual audio observer did not finish");
        foreach (Thread worker in workers) worker.Join(3000);
    }

    public static void Annotate(LaunchTrace record)
    {
        Observation obs = new Observation {Error=failure, Rate=rate, Channels=channels, Bits=bits, Workers=workers.Length};
        record.Witness = obs;
        long start = record.Origin100ns;
        long end = start + record.EndAt * 10000L;
        obs.LoadCovered = workers.Length > 0 && end < loadEnd;
        long previous = start;
        foreach (Reading r in peaks) {
            if (r.Time < start - 2000000L) continue;
            if (r.Time < start) {
                obs.PrePolls++;
                if (r.Signal == 1) obs.PreActive++;
                continue;
            }
            if (r.Time > end + 2000000L) break;
            obs.Polls++;
            obs.MaxGapMs = Math.Max(obs.MaxGapMs, (r.Time - previous) / 10000.0);
            previous = r.Time;
            if (r.Signal < 0) obs.Errors++;
            if (r.Signal == 0) obs.LastQuietMs = (r.Time - start) / 10000.0;
            if (r.Signal == 1) {
                obs.MeterMs = (r.Time - start) / 10000.0;
                break;
            }
        }
        // Longest continuous run of clean 440 Hz packets. Never use an uncertain timestamp or bridge a glitch.
        double first = -1, span = 0;
        ulong next = 0;
        foreach (Packet p in packets) {
            if (p.Time < start || p.Time > end + 2000000L) continue;
            obs.Packets++;
            if ((p.Flags & 1) != 0) obs.Discontinuities++;
            if ((p.Flags & 4) != 0) obs.TimestampErrors++;
            if (!p.Tone || (p.Flags & 5) != 0) {
                span = 0;
                continue;
            }
            double stamp = (p.Time - start) / 10000.0;
            if (span == 0 || p.Position != next || Math.Abs(stamp - (first + span)) > 5) {
                first = stamp;
                span = 0;
            }
            next = p.Position + p.Frames;
            span += p.Frames * 1000.0 / rate;
            if (span > obs.ToneSpanMs) {
                obs.ToneMs = first;
                obs.ToneSpanMs = span;
                obs.ToneEndMs = stamp + p.Frames * 1000.0 / rate;
            }
        }
    }
}
