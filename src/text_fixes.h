// Corrects a common mistake of text readers: "1 CAN FLY" for "I CAN FLY".

#pragma once

#include <cwctype>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace textfixes {

inline bool IsOneOf(std::wstring_view word,
                    std::initializer_list<std::wstring_view> list) {
    for (std::wstring_view item : list) {
        if (word == item) {
            return true;
        }
    }
    return false;
}

// Lowercase letters only, with straight apostrophes
inline std::wstring Plain(const std::wstring& word) {
    std::wstring result;
    for (wchar_t c : word) {
        if (iswalpha(c)) {
            result += static_cast<wchar_t>(towlower(c));
        } else if ((c == L'\'' || c == L'\u2019') && !result.empty()) {
            result += L'\'';
        }
    }
    while (!result.empty() && result.back() == L'\'') {
        result.pop_back();
    }
    return result;
}

// Whether `word`, with `next` behind it, is what comes after "I" and hardly
// ever after a number. "1 can" may be a can of something.
inline bool FollowsI(const std::wstring& word, const std::wstring& next) {
    if (word == L"can") {
        return IsOneOf(next, {L"even", L"be", L"see", L"do", L"run", L"fly",
                              L"not", L"never", L"always", L"still", L"go",
                              L"get", L"make", L"feel", L"hear", L"help",
                              L"only", L"also", L"just", L"finally", L"now",
                              L"tell", L"say", L"think", L"take", L"give",
                              L"come", L"have", L"live", L"walk", L"find",
                              L"handle", L"understand", L"imagine", L"wait",
                              L"remember", L"keep", L"stop", L"really"});
    }
    if (IsOneOf(word, {L"love", L"miss", L"see", L"hear", L"know"})) {
        return IsOneOf(next, {L"you", L"my", L"it", L"this", L"that", L"the",
                              L"her", L"him", L"them", L"how", L"when", L"our",
                              L"your", L"what"});
    }
    return IsOneOf(word, {L"am", L"will", L"have", L"had", L"was", L"would",
                          L"could", L"should", L"do", L"did", L"don't",
                          L"didn't", L"can't", L"cannot", L"won't", L"wasn't",
                          L"haven't", L"couldn't", L"wouldn't", L"shouldn't",
                          L"think", L"want", L"need", L"feel", L"hope",
                          L"never", L"wish", L"believe", L"promise",
                          L"remember", L"must"});
}

// "Player 1 will" is a number: "I" starts a line or comes after a word that
// joins two thoughts.
inline bool ComesBeforeI(const std::wstring& word) {
    if (word.empty()) {
        return true;
    }
    wchar_t last = word.back();
    if (last == L',' || last == L'.' || last == L'!' || last == L'?' ||
        last == L'"' || last == L'\u201D') {
        return true;
    }
    return IsOneOf(Plain(word),
                   {L"and", L"but", L"when", L"if", L"that", L"because", L"as",
                    L"so", L"what", L"than", L"then", L"until", L"while",
                    L"where", L"how", L"all", L"everything", L"before",
                    L"after", L"though", L"wish", L"know", L"think", L"or",
                    L"since", L"why"});
}

// Changes the words of one line.
inline void FixLoneOnes(std::vector<std::wstring>& words) {
    auto isOne = [](wchar_t c) { return c == L'1' || c == L'l' || c == L'|'; };
    for (size_t i = 0; i < words.size(); i++) {
        for (wchar_t c : words[i]) {
            // With another number in the line it's likely about numbers.
            if (iswdigit(c) && !(c == L'1' && isOne(words[i][0]) &&
                                 (words[i].size() == 1 || !iswdigit(words[i][1])))) {
                return;
            }
        }
    }
    for (size_t i = 0; i < words.size(); i++) {
        std::wstring& word = words[i];
        if (word.empty() || !isOne(word[0]) ||
            !ComesBeforeI(i > 0 ? words[i - 1] : std::wstring())) {
            continue;
        }
        if (word.size() == 1) {
            if (i + 1 < words.size() &&
                FollowsI(Plain(words[i + 1]),
                         i + 2 < words.size() ? Plain(words[i + 2]) : L"")) {
                word = L"I";
            }
        } else if (word[1] == L'\'' || word[1] == L'\u2019') {
            // 1'm, 1'll, 1've, 1'd
            if (IsOneOf(Plain(word.substr(2)), {L"m", L"ll", L"ve", L"d"})) {
                word[0] = L'I';
            }
        }
    }
}

// "2%" for "20/0", which is what small percent signs are often taken for; empty
// for anything else.
inline std::wstring PercentOf(const std::wstring& word) {
    constexpr std::wstring_view kZeros = L"0/0";
    if (word.size() <= kZeros.size() || !word.ends_with(kZeros)) {
        return {};
    }
    std::wstring number = word.substr(0, word.size() - kZeros.size());
    for (wchar_t c : number) {
        if (!iswdigit(c) && c != L'.' && c != L',') {
            return {};
        }
    }
    return number + L'%';
}

}  // namespace textfixes
