#pragma once

// Thumbnails in Explorer for the videos, the music and the pictures Windows cannot open itself.

#include "image/picture.h"

#include <propsys.h>
#include <thumbcache.h>

namespace lc
{

// The picture in a file, one from the beginning of a video or the cover of some music, at most `size` pixels wide and
// high.
Picture CreateThumbnail(IStream* stream, const wchar_t* name, int size);

class ThumbnailProvider final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IInitializeWithStream, IThumbnailProvider, Microsoft::WRL::FtmBase>
{
public:
    IFACEMETHODIMP Initialize(IStream* stream, DWORD mode) override;
    IFACEMETHODIMP GetThumbnail(UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alphaType) override;

private:
    wil::critical_section m_lock;
    wil::com_ptr<IStream> m_stream;
};

} // namespace lc
