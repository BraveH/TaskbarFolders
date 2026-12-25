#include "known.h"

#include <cstdio>

namespace tbf::known {

std::string Line(const std::string& text, const char* kind, DWORD timeDateStamp, DWORD sizeOfImage) {
    char start[48];
    if (sprintf_s(start, "\n%s %lX %lX ", kind, timeDateStamp, sizeOfImage) < 0) return std::string();
    const size_t at = text.find(start);  // the first line of all is a remark
    if (at == std::string::npos) return std::string();
    const size_t end = text.find('\n', at + 1);
    return end == std::string::npos ? std::string() : text.substr(at + 1, end - at);
}

std::string Table() {
    const HRSRC found = FindResourceW(nullptr, L"PLACES", RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    const void* const text = loaded ? LockResource(loaded) : nullptr;
    return text ? std::string(static_cast<const char*>(text), SizeofResource(nullptr, found)) : std::string();
}

}  // namespace tbf::known
