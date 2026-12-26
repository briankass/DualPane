// Tests src/inbox_sort.h.
#include "../src/inbox_sort.h"

#include <cstdio>

int main() {
    using inboxsort::Group;
    struct {
        const wchar_t* extension;
        Group group;
    } cases[] = {
        {L".jpg", Group::Photos},     {L".heic", Group::Photos},
        {L".png", Group::Photos},     {L".mp4", Group::Videos},
        {L".mov", Group::Videos},     {L".m4a", Group::Music},
        {L".mp3", Group::Music},      {L".pdf", Group::Documents},
        {L".docx", Group::Documents}, {L".txt", Group::Documents},
        {L".zip", Group::Other},      {L".apk", Group::Other},
        {L".exe", Group::Other},      {L"", Group::Other},
    };
    int failures = 0;
    for (const auto& test : cases) {
        bool ok = inboxsort::GroupOf(test.extension) == test.group;
        printf("%s: \"%ls\"\n", ok ? "ok" : "FAILED", test.extension);
        failures += !ok;
    }
    printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
