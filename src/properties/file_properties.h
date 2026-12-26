#pragma once

// What Explorer shows about a film or a sound: how long it takes, how large its pictures are, who made it.

#include "source/demuxer.h"

#include <propsys.h>

namespace lc
{

// The properties of an open file, under the names that Windows has for them.
wil::com_ptr<IPropertyStore> DescribeFile(const Demuxer& demuxer);

// The same for a file that nobody has opened yet. Throws when it is not one that we can play.
wil::com_ptr<IPropertyStore> ReadFileProperties(IStream* stream);

} // namespace lc
