// Running the panel without the hook: the leak and smoke tests load the DLL itself and drive the
// panel through its window messages.
#include <windows.h>

#ifdef TBF_TEST
#include <crtdbg.h>
#endif

#include "../common/util.h"
#include "log.h"
#include "look.h"
#include "panel.h"
#include "reader.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

#ifdef TBF_TEST
namespace {
_CrtMemState g_atStart;  // debug builds only: the C++ heap before the panel ran
}
#endif

extern "C" __declspec(dllexport) BOOL TbfPanelStart(const wchar_t* dataDirectory, BOOL takeFocus, BOOL dryLaunch) {
    if (!dataDirectory || !dataDirectory[0]) return FALSE;
#ifdef TBF_TEST
    _CrtMemCheckpoint(&g_atStart);
#endif
    const HMODULE self = reinterpret_cast<HMODULE>(&__ImageBase);
    tbf::panel::Options options;
    options.dataDirectory = dataDirectory;
    options.moduleDirectory = tbf::ModuleDirectory(self);
    options.takeFocus = takeFocus != FALSE;
    options.dryLaunch = dryLaunch != FALSE;
    tbf::LogOpen(options.dataDirectory);
    return tbf::panel::Start(self, options);
}

extern "C" __declspec(dllexport) BOOL TbfPanelReady() {
    return tbf::panel::Ready();
}

extern "C" __declspec(dllexport) void TbfPanelStop() {
    tbf::panel::Stop();
}

#ifdef TBF_TEST
extern "C" __declspec(dllexport) unsigned long TbfTestDeviceReferences() {
    return tbf::panel::DeviceReferencesLeft();
}

// What was read last of the taskbar's look, for the test to compare with what it is.
extern "C" __declspec(dllexport) void TbfTestLook(unsigned long* body, unsigned long* line, unsigned long* mark, float* corner,
                                                  float* plate, float* wide, float* tall, float* down, long* looked) {
    const tbf::Look look = tbf::look::Latest();
    *body = look.body, *line = look.line, *mark = look.mark.colour;
    *corner = look.corner, *plate = look.plate, *wide = look.mark.wide, *tall = look.mark.tall, *down = look.mark.down;
    *looked = tbf::look::Looked();
}

// Where the button of the folder "eight" was then.
extern "C" __declspec(dllexport) void TbfTestFound(RECT* place) {
    *place = tbf::look::Found();
}

extern "C" __declspec(dllexport) long TbfTestRecolours() {
    return tbf::panel::Recolours();
}

extern "C" __declspec(dllexport) void TbfTestTrouble(long lose, long unable) {
    tbf::panel::Trouble(lose, unable);
}

extern "C" __declspec(dllexport) long TbfTestThumbnails() {
    return tbf::panel::ThumbnailsLeft();
}

// After TbfPanelStop, with TBF_TEST_HELD set: an object for screen readers that has not been let go of.
extern "C" __declspec(dllexport) IRawElementProviderSimple* TbfTestKept() {
    return tbf::reader::Reader::Kept();
}

// After TbfPanelStop: how many C++ heap blocks the panel's life left behind.
extern "C" __declspec(dllexport) long TbfTestOwnBlocks() {
    _CrtMemState atEnd = {}, difference = {};
    _CrtMemCheckpoint(&atEnd);
    _CrtMemDifference(&difference, &g_atStart, &atEnd);
    return static_cast<long>(difference.lCounts[_NORMAL_BLOCK]);
}
#endif
