// A small strict JSON reader, enough for config.json. It never trusts its input: depth and size
// are bounded, and any mistake fails the whole parse.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace tbf::json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::wstring text;
    std::vector<Value> items;                              // array
    std::vector<std::pair<std::wstring, Value>> members;  // object

    const Value* Get(const wchar_t* key) const {
        for (const auto& member : members)
            if (member.first == key) return &member.second;
        return nullptr;
    }
    Value* Get(const wchar_t* key) { return const_cast<Value*>(static_cast<const Value*>(this)->Get(key)); }
    void Set(const wchar_t* key, const std::wstring& to);
    void Set(const wchar_t* key, bool to);
    const std::wstring& Text(const wchar_t* key) const;  // empty if it is not there, or not a text
};

// As Settings writes it: two spaces a level, UTF-8.
std::string Write(const Value& value);

bool Parse(const char* utf8, size_t length, Value& out, std::wstring* error);

}  // namespace tbf::json
