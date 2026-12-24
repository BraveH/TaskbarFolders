// Finding things by name in a folder and in all there is inside it.
#pragma once
#include <string>
#include <vector>

#include "edit.h"

namespace tbf::search {

// How well a name fits what was typed, the lower the better; -1 if it does not. Every word typed has to be
// in it; "vsc" finds Visual Studio Code as well. Case and accents make no difference.
int Fit(const std::wstring& name, const std::wstring& typed);

// What fits in `folder`, at any depth: the best first, and among equals in the order they are there.
std::vector<edit::Address> Find(const Config& config, const std::wstring& typed, const edit::Address& folder, size_t most);

}  // namespace tbf::search
