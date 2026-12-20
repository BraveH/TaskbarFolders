// Starts things on a thread of their own, so a slow launch never stalls the panel (which shares
// its input queue with the taskbar while it is open). The starting itself is TbfOpen.exe's job.
#pragma once
#include <string>
#include <vector>

namespace tbf::launch {

// Resolve: `target` is the data directory, whose shortcuts TbfOpen.exe is to read.
// Jump and Follow: `command` is what TbfOpen.exe is to be given (common\run.h, --jump, --follow).
enum class Verb { Open, RunAsAdmin, ShowInExplorer, Resolve, Jump, Follow };

struct Request {
    std::wstring target;
    std::wstring args;
    std::wstring workingDir;
    Verb verb = Verb::Open;
    std::vector<std::wstring> command;
};

// `moduleDirectory` is where TbfOpen.exe is. A dry run only logs, for the tests.
void Start(bool dryRun, const std::wstring& moduleDirectory);
void Post(Request request);
void Stop();  // returns when the thread has ended and released everything

}  // namespace tbf::launch
