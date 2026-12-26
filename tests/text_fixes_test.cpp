// Tests src/text_fixes.h.
#include "../src/text_fixes.h"

#include <cstdio>
#include <sstream>

int failures = 0;

void Check(const wchar_t* line, const wchar_t* expected) {
    std::wistringstream in(line);
    std::vector<std::wstring> words;
    for (std::wstring word; in >> word;) {
        words.push_back(word);
    }
    textfixes::FixLoneOnes(words);
    std::wstring result;
    for (const std::wstring& word : words) {
        result += (result.empty() ? L"" : L" ") + word;
    }
    bool ok = result == expected;
    printf("%s: %ls -> %ls\n", ok ? "ok" : "FAILED", line, result.c_str());
    failures += !ok;
}

void Same(const wchar_t* line) { Check(line, line); }

int main() {
    Check(L"1 CAN EVEN FLY", L"I CAN EVEN FLY");
    Check(L"1 will always love you", L"I will always love you");
    Check(L"1 love you", L"I love you");
    Check(L"l am here, and 1 want more", L"I am here, and I want more");
    Check(L"1'm okay now!", L"I'm okay now!");
    Check(L"| don't know", L"I don't know");
    Check(L"when 1 was young", L"when I was young");
    Same(L"I CAN RUN LIKE A PUPPY AGAIN!");
    Same(L"1 cup flour");
    Same(L"1 can black beans");
    Same(L"1 can of corn");
    Same(L"1 love");
    Same(L"Player 1 will start");
    Same(L"1 will be 20 minutes late");
    Same(L"Step 1");
    Same(L"1");
    Same(L"1 like");
    Same(L"11 will do");
    Same(L"");
    for (auto [word, expected] : {std::pair{L"20/0", L"2%"}, {L"3.50/0", L"3.5%"},
                                  {L"0/0", L""}, {L"20/10", L""}, {L"a0/0", L""}}) {
        bool ok = textfixes::PercentOf(word) == expected;
        printf("%s: percent %ls\n", ok ? "ok" : "FAILED", word);
        failures += !ok;
    }
    printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
