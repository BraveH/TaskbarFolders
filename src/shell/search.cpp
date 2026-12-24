#include "search.h"

#include <windows.h>

#include <algorithm>

namespace tbf::search {
namespace {

bool Apart(wchar_t c) {
    return c == L' ' || c == L'-' || c == L'_' || c == L'.' || c == L'(' || c == L'/' || c == 0x00A0;
}

int Where(const wchar_t* name, int length, const std::wstring& word) {
    return FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC,
                           name, length, word.c_str(), static_cast<int>(word.size()), nullptr, nullptr, nullptr, 0);
}

// 0 at the start of the name, 1 at the start of a word of it, 3 anywhere; -1 not in it.
int FitWord(const std::wstring& name, const std::wstring& word) {
    int best = -1;
    for (int from = 0; from < static_cast<int>(name.size());) {
        const int found = Where(name.c_str() + from, static_cast<int>(name.size()) - from, word);
        if (found < 0) break;
        const int at = from + found;
        const int fit = at == 0 ? 0 : Apart(name[at - 1]) ? 1 : 3;
        if (best < 0 || fit < best) best = fit;
        if (best <= 1) break;
        from = at + 1;
    }
    return best;
}

std::wstring Initials(const std::wstring& name) {
    std::wstring initials;
    for (size_t i = 0; i < name.size(); ++i)
        if (!Apart(name[i]) && (i == 0 || Apart(name[i - 1]))) initials += name[i];
    return initials;
}

struct Hit {
    int fit, order;
    edit::Address at;
};

void Look(const Item& folder, const edit::Address& at, const std::wstring& typed, std::vector<Hit>& hits) {
    for (int i = 0; i < static_cast<int>(folder.items.size()); ++i) {
        const Item& item = folder.items[i];
        const int fit = Fit(item.name, typed);
        if (fit < 0 && !item.isFolder) continue;
        const edit::Address here = at.Child(i);
        if (fit >= 0) hits.push_back({fit, static_cast<int>(hits.size()), here});
        if (item.isFolder) Look(item, here, typed, hits);
    }
}

}  // namespace

int Fit(const std::wstring& name, const std::wstring& typed) {
    int worst = -1;
    for (size_t at = 0; at < typed.size();) {
        if (typed[at] == L' ') {
            ++at;
            continue;
        }
        const size_t space = typed.find(L' ', at);
        const std::wstring word = typed.substr(at, space == std::wstring::npos ? space : space - at);
        at += word.size();
        int fit = FitWord(name, word);
        if (fit != 0 && fit != 1 && word.size() > 1) {
            const std::wstring initials = Initials(name);
            if (initials.size() > 1 && Where(initials.c_str(), static_cast<int>(initials.size()), word) == 0) fit = 2;
        }
        if (fit < 0) return -1;
        worst = (std::max)(worst, fit);
    }
    return worst;
}

std::vector<edit::Address> Find(const Config& config, const std::wstring& typed, int first, size_t most) {
    std::vector<Hit> hits;
    const int roots = static_cast<int>(config.folders.size());
    for (int turn = -1; turn < roots; ++turn) {
        const int root = turn < 0 ? first : turn;
        if (root < 0 || root >= roots || (turn >= 0 && root == first)) continue;
        edit::Address at;
        at.root = root;
        // The other folders on the taskbar can be opened from here too.
        if (turn >= 0)
            if (const int fit = Fit(config.folders[root].name, typed); fit >= 0)
                hits.push_back({fit, static_cast<int>(hits.size()), at});
        Look(config.folders[root], at, typed, hits);
    }
    std::sort(hits.begin(), hits.end(),
              [](const Hit& a, const Hit& b) { return a.fit != b.fit ? a.fit < b.fit : a.order < b.order; });
    if (hits.size() > most) hits.resize(most);
    std::vector<edit::Address> found;
    found.reserve(hits.size());
    for (Hit& hit : hits) found.push_back(std::move(hit.at));
    return found;
}

}  // namespace tbf::search
