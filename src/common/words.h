// What the panel and TbfOpen.exe say, in the user's language. The English is written where it is said and
// is the key to the others: languages\<code>.json, "panel", which build.ps1 compiles in (gen\words.gen.h).
// Settings (editor\Words.cs) reads the same files, and languages\README.md says what is in one. A text
// without a translation is said in English.
#pragma once
#include <string>
#include <vector>

namespace tbf::words {

// "en", "ar" or the like, or empty for the language Windows is shown in. For the whole process.
void Use(const std::wstring& language);
const wchar_t* Language();  // the one in use
bool RightToLeft();
bool Translated();  // it is not English
// Whether someone whose Windows is set to `locale` ("ar-SA") reads the language in use.
bool IsOf(const wchar_t* locale);
const wchar_t* Dates();  // whose dates go with it, if not the user's own

const wchar_t* Say(const wchar_t* english);
// With {0}, {1} filled in.
std::wstring Say(const wchar_t* english, const std::vector<std::wstring>& parts);
// A text that depends on a number, which is also its {0}. English has two forms, apart by a bar: for one,
// and for the rest. A translation has as many as its language does.
std::wstring Count(const wchar_t* english, int number);

// Which form a number takes in the language in use, from 0.
int FormOf(int number);

}  // namespace tbf::words
