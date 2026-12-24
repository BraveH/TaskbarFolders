// What the panel and TbfOpen.exe say, in the user's language. The English is written where it is said and
// is the key to the others: languages\<code>.json, "panel", which build.ps1 compiles in (gen\words.h).
// Settings (editor\Words.cs) reads the same files. A text without a translation is said in English.
#pragma once
#include <string>
#include <vector>

namespace tbf::words {

// "en", "ar" or the like, or empty for the language Windows is shown in. For the whole process.
void Use(const std::wstring& language);
const wchar_t* Language();  // the one in use
bool RightToLeft();

const wchar_t* Say(const wchar_t* english);
// With {0}, {1} filled in.
std::wstring Say(const wchar_t* english, const std::vector<std::wstring>& parts);
// A text that depends on a number, which is also its {0}. English has two forms, apart by a bar: for one,
// and for the rest. A translation has as many as its language does.
std::wstring Count(const wchar_t* english, int number);

// Which form a number takes, of the six Arabic has (none, one, two, a few, many, the rest) or English's two.
int FormOf(const wchar_t* language, int number);

}  // namespace tbf::words
