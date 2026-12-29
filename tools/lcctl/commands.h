#pragma once

// The commands of lcctl. Each one takes the arguments after its name and returns the exit code.

#include "product.h"

#include <string>
#include <string_view>
#include <vector>

namespace lcctl
{

using Arguments = std::vector<std::wstring_view>;

int ShowStatus(Arguments arguments);
int Install(Arguments arguments);
int Uninstall(Arguments arguments);
int Update(Arguments arguments);
int Probe(Arguments arguments);

// A mistake on the command line; the usage is shown along with it.
struct UsageError
{
    std::wstring message;
};

// These remove what they find from the arguments.
bool TakeFlag(Arguments& arguments, std::wstring_view flag);
std::wstring_view TakeValue(Arguments& arguments, std::wstring_view description);

void ExpectNoMore(const Arguments& arguments);

// The code of an error, and what Windows says about it.
std::wstring DescribeError(HRESULT code);

} // namespace lcctl
