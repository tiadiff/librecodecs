#pragma once

// Draws a model as somebody sees it who looks at it from the front and from above. Explorer shows that.

#include "image/model_file.h"
#include "image/picture_reader.h"

namespace lc
{

class ModelReader final : public PictureReader
{
public:
    // Throws when there is nothing to see.
    explicit ModelReader(Model model);

    int Width() const noexcept override { return kSize; }
    int Height() const noexcept override { return kSize; }
    bool HasAlpha() const noexcept override { return true; }
    Picture Decode(int maxSize = 0) override;

    // Where somebody stands who looks at a model whose third axis goes up
    static Model::Point TowardsViewer() noexcept;

private:
    static constexpr int kSize = 1024;

    Model m_model;
};

} // namespace lc
