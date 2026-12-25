// Starts things on a thread of their own, so a slow launch never stalls the panel (which shares
// its input queue with the taskbar while it is open). The starting itself is TbfOpen.exe's job.
#pragma once
#include <string>
#include <vector>

namespace tbf::launch {

// Resolve: `target` is the data directory, whose shortcuts TbfOpen.exe is to read.
// From Jump on, `command` is what TbfOpen.exe is to be given (common\run.h). An Edit is waited for before
// anything else is started, so that one change to the folders finds what the one before it has left.
enum class Verb { Open, RunAsAdmin, ShowInExplorer, Properties, Resolve, Jump, Follow, Edit, OpenAll, List, Spots, End, Drop };

struct Request {
    std::wstring target;
    std::wstring args;
    std::wstring workingDir;
    Verb verb = Verb::Open;
    std::vector<std::wstring> command;
    bool docked = false;  // in a folder opened from the Dock of RustyFiles
};

// `moduleDirectory` is where TbfOpen.exe is. A dry run only logs, for the tests.
void Start(bool dryRun, const std::wstring& moduleDirectory);
void Post(Request request);
bool EditFailed();  // since this was last asked
// Whether TbfOpen.exe is still finding out where the taskbar's buttons are. There is one of it at most, and it
// is ended if it takes far too long; `failed` says that this has just happened.
bool FindingSpots(bool* failed);
void Stop();  // returns when the thread has ended and released everything

}  // namespace tbf::launch
