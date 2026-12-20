// Reading a shortcut, for TbfOpen.exe.
#pragma once
#include <string>

namespace tbf::shortcut {

struct Shortcut {
    std::wstring target;  // the file it leads to; empty for an installed app's shortcut
    std::wstring appId;   // the AppUserModelID it carries, if any
    bool hasArguments = false;
    std::wstring Program() const;  // the target, if that is a program
};

// Empty fields for what cannot be told.
Shortcut Read(const std::wstring& path);

// What to file a program under, given what its own file or shortcut says. Where that is only its
// path, and the Start menu lists the program under a name of its own, that name: it is what pinning
// it from there would carry, and where its recent files are kept while it is closed. Reading that
// list takes about a second, the first time in a process.
std::wstring Preferred(const std::wstring& exe, const std::wstring& said, bool hasArguments);

}  // namespace tbf::shortcut
