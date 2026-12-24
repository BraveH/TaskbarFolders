// Which open windows belong to an item of a folder, the way the taskbar groups windows: by
// AppUserModelID where both sides have one, else by program. Pinned or not makes no difference.
#pragma once
#include <windows.h>

#include <shobjidl.h>
#include <wrl/client.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "config.h"

namespace tbf::apps {

struct Identity {
    std::wstring exe;    // the program's full path
    std::wstring appId;  // its AppUserModelID
    bool Any() const { return !exe.empty() || !appId.empty(); }
};

// Whether an AppUserModelID is one made up from the program's path, not one that a program or its
// shortcut chose.
bool Derived(const std::wstring& appId);

// What a program or a shortcut stands for. A shortcut with arguments and an identity of its own (a
// web app in a browser, say) is not the program: the program's other windows are not its own.
Identity Filed(const std::wstring& exe, const std::wstring& appId, bool hasArguments);

// An item's line in targets.tsv.
std::wstring Key(const Item& item);

// The taskbar's own answers, from the shell's application resolver: what decides which button a
// window belongs to and what a pin is filed under. Its interface is not published, so it is asked
// only on the Windows build it was checked on; elsewhere every answer is empty, and matching goes
// by what windows and shortcuts say of themselves.
class Resolver {
public:
    std::wstring ForWindow(HWND window);
    std::wstring ForShortcut(const std::wstring& path);
    std::wstring ForLink(IShellLinkW* link, const std::wstring& program);  // a shortcut not on disk
    std::wstring ForProgram(const std::wstring& exe, const std::wstring& args, const std::wstring& workingDir);

private:
    IUnknown* Get();
    Microsoft::WRL::ComPtr<IUnknown> resolver_;
    bool tried_ = false;
};
#ifdef TBF_TEST
extern bool g_keepResolverAnswers;  // a deliberate leak, for the leak test's canary
#endif

struct NoCase {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

// What the items stand for. An installed app says so itself. What a program or a shortcut is filed
// under has to be asked of the shell, which TbfOpen.exe does (--resolve) so that explorer does
// not; what it found is in targets.tsv in the data directory.
class Targets {
public:
    bool Load(const std::wstring& dataDirectory);  // reads again only when the file has changed; true if it did
    Identity Of(const Item& item) const;
    void Clear() { *this = Targets(); }

private:
    std::map<std::wstring, Identity, NoCase> links_;
    unsigned long long written_ = 0;
};

struct Window {
    HWND handle;
    std::wstring exe, appId;
};

// The windows the taskbar would have buttons for, the front one first, each with what the taskbar
// files it under. Asks nothing of the windows themselves, so a hung program cannot stall the caller.
// The shell is asked on a thread that lasts as long as the process (see apps.cpp).
std::vector<Window> OpenWindows();
size_t Buttons();  // which windows the taskbar has buttons for, as one number to tell a change by
// Before the DLL leaves: waits, though not for ever, for an answer that was left behind.
void Settle();
std::vector<HWND> WindowsOf(const Identity& identity, const std::vector<Window>& windows);

// The same windows, made ready to be asked about a great many items.
class Running {
public:
    Running() = default;
    explicit Running(const std::vector<Window>& windows);
    bool Has(const Identity& identity) const;  // WindowsOf would find some

private:
    std::set<std::wstring, NoCase> appIds_, programs_, plain_;  // plain_: of windows without a name of their own
};

}  // namespace tbf::apps
