#pragma once
#include <string>

namespace tbf {

// Lines go to shell.log in the data directory, which is kept under a megabyte (one older copy).
void LogOpen(const std::wstring& dataDirectory);
void Log(const wchar_t* format, ...);

}  // namespace tbf
