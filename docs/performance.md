# How fast is it?

Version 0.14.0 and version 0.13.0, on the same computer and with the same films: a Core i7-11700K with an RTX 4070 and
the Intel UHD 750 in the processor, 32 GB of memory and Windows 11. All films are test pictures made with FFmpeg, so
the numbers say how the formats compare, not how a film of yours will play. Other programs were running, as they do.

## How films play

![Three films in 4K with 0.13.0 and 0.14.0](images/0.14.0-playback.png)

Each film was played for ten seconds at its normal speed, without sound, by the media engine that the media player of
Windows 11 uses. Every picture was scaled to a screen in Full HD, as a player does it. Then came four jumps to other
places. The numbers are medians of five rounds in random order. Where there is only one, the versions differ by less
than 15 %.

| Film | Pictures shown | Until it starts | Longest standstill | After a jump | Memory |
|---|---:|---:|---:|---:|---:|
| Motion JPEG 2000, 4K, 30 fps | 41 → **100** % | 1.2 → **0.3** s | 1.57 → **0.04** s | 2.1 → **0.4** s | 1.9 → **0.6** GB |
| Motion JPEG 2000, Full HD, 30 fps | 100 % | 0.3 → **0.2** s | 0.04 s | 0.3 → **0.1** s | 0.3 → **0.2** GB |
| JPEG 2000 for cinemas, 4K, 12 bits, 24 fps | 54 → **72** % | 2.9 → **0.7** s | 3.15 → **0.16** s | 6.6 → **0.7** s | 3.2 → **2.6** GB |
| HEVC 4:2:0, 4K, 12 bits, film grain, 30 fps | 45 → **100** % | 1.0 → **0.4** s | 0.32 → **0.04** s | 1.6 → **0.4** s | 1.5 → **0.7** GB |
| HEVC 4:2:2, 4K, 12 bits, film grain, 30 fps | 100 % | 0.4 s | 0.04 s | 0.3 s | 0.8 GB |
| HEVC 4:2:2, 4K, 10 bits, 60 fps | 100 % | 0.3 s | 0.03 s | 0.5 s | 0.9 GB |
| HEVC 4:2:2, 4K, 10 bits, film grain, 60 fps | 100 % | 0.3 s | 0.03 s | 0.5 s | 0.8 GB |
| HEVC 4:2:0, 4K, 10 bits, 60 fps | 100 % | 0.2 s | 0.03 s | 0.1 s | 0.4 GB |
| H.264 4:2:2, 4K, 10 bits, 30 fps | 100 % | 0.3 s | 0.04 s | 0.1 s | 0.8 GB |
| Apple ProRes 422 HQ, 4K, 30 fps | 100 % | 0.3 s | 0.04 s | 0.1 s | 0.9 GB |
| Avid DNxHR HQ, 4K, 30 fps | 100 % | 0.3 s | 0.04 s | 0.2 s | 1.0 GB |
| GoPro CineForm, 4K, 30 fps | 100 % | 0.9 → **0.3** s | 0.04 s | 0.6 → **0.2** s | 2.2 → **0.9** GB |
| FFV1 4:2:2, 4K, 10 bits, 30 fps | 100 % | 0.5 s | 0.04 s | 0.7 → **0.6** s | 0.7 GB |

*Pictures shown* are those that reached the screen, of those that the film has for this time. A *standstill* is the
longest time without a new one: 0.04 seconds are nothing but the rhythm of a film with 30 pictures per second. *Memory*
is the most that the program needed at any time. The picture above comes from a second series, in which other programs
needed more of the processor, so its numbers are a little different.

## When the computer is too slow

The last film in the picture was played by only 2 of the 16 logical processors, and without a graphics card that knows
the format. That is not enough for 60 pictures per second in 4K. Since 0.14.0, the decoder
[leaves out pictures](architecture.md#when-the-computer-is-too-slow) that no other one needs when the player says that
it is late. In five rounds, 46 % of the pictures were shown instead of 23 %, and the longest standstill was 0.16 seconds
instead of 1.25. Without this step, but with everything else that is new, it was 36 % and 0.56 seconds.

## How fast the decoders are

![Pictures per second of eleven films with 0.13.0 and 0.14.0](images/0.14.0-speed.png)

Here nobody waits for the clock: the decoder gets the film as fast as it can take it, and leaves nothing out. A film
plays without a hitch if this is well above its own speed, because other programs, the sound and the player need
something as well.

## What this does not say

- It is one computer. Other processors, graphics cards and drivers behave differently, above all with 4:2:2 and 12 bits.
- `lcctl probe <file> --details` measures a film of yours.
- [Reports](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/issues) from other computers are welcome.
