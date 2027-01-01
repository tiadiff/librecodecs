#pragma once

// What somebody sees who wants to sing along: the lines around the one that is sung, and how far that one has come.

#include "midi/text_painter.h"
#include "midi/words.h"

#include <map>

namespace lc
{

class SongScreen
{
public:
    static constexpr int kWidth = 1920;
    static constexpr int kHeight = 1080;
    static constexpr int kRate = 30;                                  // pictures per second
    static constexpr size_t kSize = size_t{3} * kWidth * kHeight / 2; // of a picture, in the format NV12

    // Nothing if a song has no words, or if this computer cannot draw them.
    static std::unique_ptr<SongScreen> Create(const MidiFile& song);

    SongScreen(const MidiFile& song, std::vector<SongLine> lines);

    // Fills all of the picture.
    void Draw(int64_t time, std::span<uint8_t> picture);

private:
    // Lines without a long pause between them.
    struct Verse
    {
        size_t first = 0;
        size_t last = 0;
        int64_t begin = 0; // when it can be seen
        int64_t end = 0;
    };

    void FindVerses();
    void FindChanges();
    void PaintBackground();
    void PaintTitle(const MidiFile& song);
    void ChooseSize();
    const TextShape& ShapeOf(size_t line);
    int Distance(size_t line);
    void DrawTitle(float opacity, std::span<uint8_t> picture) const;
    void DrawVerse(const Verse& verse, int64_t time, std::span<uint8_t> picture);
    void DrawCountdown(int64_t rest, int bottom, float opacity, std::span<uint8_t> picture) const;

    const TextPainter m_painter;
    const int64_t m_duration;
    const std::vector<SongLine> m_lines;
    std::vector<Verse> m_verses;
    std::vector<int64_t> m_changes; // when each line comes to the middle
    float m_size = 0;               // of the letters
    std::vector<uint8_t> m_background;
    TextShape m_title;
    TextShape m_artist;
    TextShape m_dot;
    std::map<size_t, TextShape> m_shapes; // of the lines that can be seen
};

} // namespace lc
