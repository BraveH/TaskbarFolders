#include "json.h"

#include <windows.h>

#include <cwchar>

namespace tbf::json {
namespace {

constexpr int kDeepest = 200;  // a folder level takes two: its object and its list

class Parser {
public:
    Parser(const wchar_t* text, size_t length) : at_(text), end_(text + length) {}

    bool Document(Value& out) {
        if (!ValueAt(out, 0)) return false;
        Space();
        return at_ == end_ ? true : Fail(L"text after the document");
    }
    const std::wstring& Error() const { return error_; }

private:
    bool Fail(const wchar_t* why) {
        if (error_.empty()) error_ = why;
        return false;
    }
    void Space() {
        while (at_ < end_ && (*at_ == L' ' || *at_ == L'\t' || *at_ == L'\r' || *at_ == L'\n')) ++at_;
    }
    bool Word(const wchar_t* word) {
        const size_t length = wcslen(word);
        if (static_cast<size_t>(end_ - at_) < length || wcsncmp(at_, word, length) != 0) return Fail(L"unknown word");
        at_ += length;
        return true;
    }
    bool ValueAt(Value& out, int depth) {
        if (depth > kDeepest) return Fail(L"nested too deeply");
        Space();
        if (at_ == end_) return Fail(L"ends early");
        switch (*at_) {
            case L'{': return Object(out, depth);
            case L'[': return Array(out, depth);
            case L'"': out.type = Type::String; return String(out.text);
            case L't': out.type = Type::Bool; out.boolean = true; return Word(L"true");
            case L'f': out.type = Type::Bool; out.boolean = false; return Word(L"false");
            case L'n': out.type = Type::Null; return Word(L"null");
            default: return Number(out);
        }
    }
    bool Object(Value& out, int depth) {
        out.type = Type::Object;
        ++at_;
        Space();
        if (at_ < end_ && *at_ == L'}') return ++at_, true;
        for (;;) {
            Space();
            std::wstring key;
            if (at_ == end_ || *at_ != L'"' || !String(key)) return Fail(L"expected a name");
            Space();
            if (at_ == end_ || *at_++ != L':') return Fail(L"expected a colon");
            out.members.emplace_back(std::move(key), Value());
            if (!ValueAt(out.members.back().second, depth + 1)) return false;
            Space();
            if (at_ == end_) return Fail(L"ends early");
            const wchar_t next = *at_++;
            if (next == L'}') return true;
            if (next != L',') return Fail(L"expected a comma");
        }
    }
    bool Array(Value& out, int depth) {
        out.type = Type::Array;
        ++at_;
        Space();
        if (at_ < end_ && *at_ == L']') return ++at_, true;
        for (;;) {
            out.items.emplace_back();
            if (!ValueAt(out.items.back(), depth + 1)) return false;
            Space();
            if (at_ == end_) return Fail(L"ends early");
            const wchar_t next = *at_++;
            if (next == L']') return true;
            if (next != L',') return Fail(L"expected a comma");
        }
    }
    bool Hex(wchar_t& out) {
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            if (at_ == end_) return Fail(L"ends early");
            const wchar_t c = *at_++;
            value <<= 4;
            if (c >= L'0' && c <= L'9') value |= c - L'0';
            else if (c >= L'a' && c <= L'f') value |= c - L'a' + 10;
            else if (c >= L'A' && c <= L'F') value |= c - L'A' + 10;
            else return Fail(L"bad \\u escape");
        }
        out = static_cast<wchar_t>(value);
        return true;
    }
    bool String(std::wstring& out) {
        ++at_;  // the opening quote
        out.clear();
        while (at_ < end_) {
            const wchar_t c = *at_++;
            if (c == L'"') return true;
            if (c < 0x20) return Fail(L"control character in a string");
            if (c != L'\\') {
                out.push_back(c);
                continue;
            }
            if (at_ == end_) break;
            const wchar_t escaped = *at_++;
            switch (escaped) {
                case L'"': case L'\\': case L'/': out.push_back(escaped); break;
                case L'b': out.push_back(L'\b'); break;
                case L'f': out.push_back(L'\f'); break;
                case L'n': out.push_back(L'\n'); break;
                case L'r': out.push_back(L'\r'); break;
                case L't': out.push_back(L'\t'); break;
                case L'u': {
                    wchar_t unit = 0;
                    if (!Hex(unit)) return false;
                    out.push_back(unit);
                    break;
                }
                default: return Fail(L"unknown escape");
            }
        }
        return Fail(L"unterminated string");
    }
    bool Number(Value& out) {
        const wchar_t* start = at_;
        while (at_ < end_ && (wcschr(L"+-.eE", *at_) || (*at_ >= L'0' && *at_ <= L'9'))) ++at_;
        if (at_ == start || at_ - start > 63) return Fail(L"unexpected character");
        wchar_t digits[64] = {};
        wmemcpy(digits, start, static_cast<size_t>(at_ - start));
        wchar_t* stopped = nullptr;
        out.type = Type::Number;
        out.number = wcstod(digits, &stopped);
        return *stopped == L'\0' ? true : Fail(L"bad number");
    }

    const wchar_t* at_;
    const wchar_t* end_;
    std::wstring error_;
};

}  // namespace

bool Parse(const char* utf8, size_t length, Value& out, std::wstring* error) {
    if (length >= 3 && utf8[0] == '\xEF' && utf8[1] == '\xBB' && utf8[2] == '\xBF') {
        utf8 += 3;
        length -= 3;
    }
    std::wstring text;
    if (length) {
        const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(length), nullptr, 0);
        if (needed <= 0) {
            if (error) *error = L"not UTF-8";
            return false;
        }
        text.resize(static_cast<size_t>(needed));
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(length), &text[0], needed);
    }
    Parser parser(text.data(), text.size());
    if (parser.Document(out)) return true;
    if (error) *error = parser.Error();
    return false;
}

namespace {

Value& Member(Value& object, const wchar_t* key) {
    if (Value* const there = object.Get(key)) return *there;
    object.members.emplace_back(key, Value());
    return object.members.back().second;
}

void Quote(std::string& out, const std::wstring& text) {
    std::wstring escaped;
    for (const wchar_t c : text) {
        if (c == L'"' || c == L'\\') {
            escaped += L'\\';
            escaped += c;
        } else if (c < 0x20) {
            wchar_t code[8];
            swprintf_s(code, L"\\u%04x", static_cast<unsigned>(c));
            escaped += code;
        } else {
            escaped += c;
        }
    }
    const int from = static_cast<int>(escaped.size());
    const int length = WideCharToMultiByte(CP_UTF8, 0, escaped.data(), from, nullptr, 0, nullptr, nullptr);
    std::string bytes(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, escaped.data(), from, bytes.data(), length, nullptr, nullptr);
    out += '"' + bytes + '"';
}

void WriteTo(std::string& out, const Value& value, int level) {
    const auto line = [&out](int depth) {
        out += "\r\n";
        out.append(2 * depth, ' ');
    };
    switch (value.type) {
        case Type::Null: out += "null"; return;
        case Type::Bool: out += value.boolean ? "true" : "false"; return;
        case Type::String: Quote(out, value.text); return;
        case Type::Number: {
            char number[40];
            if (value.number > -1e15 && value.number < 1e15 && value.number == static_cast<double>(static_cast<long long>(value.number)))
                sprintf_s(number, "%lld", static_cast<long long>(value.number));
            else
                sprintf_s(number, "%.17g", value.number);
            out += number;
            return;
        }
        case Type::Array:
            out += '[';
            for (size_t i = 0; i < value.items.size(); ++i) {
                if (i) out += ',';
                line(level + 1);
                WriteTo(out, value.items[i], level + 1);
            }
            if (!value.items.empty()) line(level);
            out += ']';
            return;
        case Type::Object:
            out += '{';
            for (size_t i = 0; i < value.members.size(); ++i) {
                if (i) out += ',';
                line(level + 1);
                Quote(out, value.members[i].first);
                out += ": ";
                WriteTo(out, value.members[i].second, level + 1);
            }
            if (!value.members.empty()) line(level);
            out += '}';
            return;
    }
}

}  // namespace

void Value::Set(const wchar_t* key, const std::wstring& to) {
    Value& member = Member(*this, key);
    member = Value();
    member.type = Type::String;
    member.text = to;
}

void Value::Set(const wchar_t* key, bool to) {
    Value& member = Member(*this, key);
    member = Value();
    member.type = Type::Bool;
    member.boolean = to;
}

const std::wstring& Value::Text(const wchar_t* key) const {
    static const std::wstring none;
    const Value* const member = Get(key);
    return member && member->type == Type::String ? member->text : none;
}

std::string Write(const Value& value) {
    std::string out;
    WriteTo(out, value, 0);
    return out;
}

}  // namespace tbf::json
