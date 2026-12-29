#pragma once

// Browsers write a recording from the beginning to the end without ever going back, and a program that is closed while
// it records cannot do so any more. Then nobody has written down how long the film is, nor where a time is in it.
// Windows shows it without a length, and it is not possible to jump.

#include "common/ffmpeg.h"

namespace lc
{

// Whether an MP4 or QuickTime file consists of fragments, each with a description of its own, so that a recording is of
// use up to where it was interrupted. The source of Windows only knows how long the first or all but the last are.
bool HasFragments(const AVFormatContext& context);

// Whether somebody has recorded what a station sent over the web with Windows Media. Its header was written before
// anybody knew how long the broadcast would take.
bool WasLive(const AVFormatContext& context);

// Finds the way in a Matroska or WebM file without an index. Its pictures and sounds are in clusters of a few seconds,
// and each begins with its time. All times are in units of the file, like those of its streams.
class ClusterFinder
{
public:
    struct Cluster
    {
        int64_t place = 0;
        int64_t time = 0; // of its first frame
    };

    // Nothing if the file says how long it is, unless that is not to be trusted, or it is not a Matroska file, or there
    // are no clusters. The position in the file stays as it is.
    static std::optional<ClusterFinder> Create(const AVFormatContext& context, bool isLengthDoubtful = false);

    // The time of the last frame.
    int64_t End() const noexcept { return m_end; }

    // The last cluster that begins at a time, or before it. If there is none, the first one.
    Cluster Find(int64_t time) const;

private:
    // From the first frame that is shown to the end of the last one.
    struct Span
    {
        int64_t begin = 0;
        int64_t end = 0;
    };

    explicit ClusterFinder(AVIOContext* file) : m_file(file), m_size(avio_size(file)) {}

    // The first one that begins between two places.
    std::optional<Cluster> FindNext(int64_t begin, int64_t end) const;
    Cluster FindLastBefore(int64_t time) const;
    // Looks at no more than the given number of bytes.
    Span ReadSpan(const Cluster& cluster, int64_t longest) const;

    AVIOContext* m_file;
    int64_t m_size;
    Cluster m_first;
    Cluster m_last;
    int64_t m_end = 0;
};

} // namespace lc
