// Finding things by name in every folder there is.
#pragma once
#include <string>
#include <vector>

#include "edit.h"

namespace tbf::search {

// How well a name fits what was typed, the lower the better; -1 if it does not. Every word typed has to be
// in it; "vsc" finds Visual Studio Code as well. Case and accents make no difference.
int Fit(const std::wstring& name, const std::wstring& typed);

// The best first, and among equals those in folder `first` before the others'.
std::vector<edit::Address> Find(const Config& config, const std::wstring& typed, int first, size_t most);

}  // namespace tbf::search
