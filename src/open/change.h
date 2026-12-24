// Changing config.json for the panel: TbfOpen.exe --edit (common\run.h). What the file says besides, and
// anything a newer version has added to it, stays as it is.
#pragma once
#include <string>

#include "../shell/json.h"

namespace tbf::change {

struct Request {
    std::wstring kind;    // one of edit::kNames
    std::wstring item;    // edit::Text of it
    std::wstring folder;  // where to
    int index = 0;
    std::wstring name;
};

// In the file's contents; false if what it is about is no longer there. `undo` is what a removal leaves for
// putting it back, and what putting back reads.
bool Apply(json::Value& config, const Request& request, json::Value& undo);

// In the file, as one step: read, changed, written whole. One at a time, also with Settings.
bool Make(const std::wstring& dataDirectory, const Request& request);

}  // namespace tbf::change
