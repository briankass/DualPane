// Tests src/file_locks.h on a real Windows PC: starts copies of itself that
// hold files open, and checks that they are found and closed.
#include "../src/file_locks.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace filelocks;

int failures = 0;

void Check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    fflush(stdout);
    failures += !ok;
}

HANDLE g_held = nullptr;
bool g_lingering = false;  // Stays when its window closes
HWND g_window = nullptr;

LRESULT CALLBACK HolderProc(HWND window, UINT message, WPARAM wParam,
                            LPARAM lParam) {
    if (message == WM_CLOSE && GetPropW(window, L"stubborn")) {
        return 0;
    }
    if (message == WM_DESTROY && !g_lingering) {
        PostQuitMessage(0);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// The copy: opens the file and keeps it, with or without a window.
int Hold(const std::wstring& mode, const std::wstring& path,
         const std::wstring& ready) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return 2;
    }
    if (mode == L"lingering") {
        g_lingering = true;
        SetTimer(nullptr, 0, 100, [](HWND, UINT, UINT_PTR, DWORD) {
            // Its window is gone but the program stays
            if (g_window && !IsWindow(g_window)) {
                CloseHandle(g_held);
                g_held = nullptr;
                Sleep(60000);
            }
        });
    }
    g_held = file;
    if (mode != L"plain") {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = HolderProc;
        wc.lpszClassName = L"Holder";
        RegisterClassW(&wc);
        HWND window = CreateWindowW(L"Holder", L"Holder", WS_OVERLAPPEDWINDOW,
                                    0, 0, 200, 200, nullptr, nullptr, nullptr,
                                    nullptr);
        g_window = window;
        if (mode == L"stubborn") {
            SetPropW(window, L"stubborn", reinterpret_cast<HANDLE>(1));
        }
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, ready.c_str());
    SetEvent(event);
    if (mode == L"plain") {
        Sleep(60000);
        return 0;
    }
    SetTimer(nullptr, 0, 60000, [](HWND, UINT, UINT_PTR, DWORD) { exit(3); });
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        DispatchMessageW(&msg);
    }
    return 0;
}

struct Holder {
    PROCESS_INFORMATION process = {};
    Holder(PCWSTR mode, const std::wstring& path) {
        static int number = 0;
        std::wstring name = L"file_locks_test_" +
                            std::to_wstring(GetCurrentProcessId()) + L"_" +
                            std::to_wstring(number++);
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
        WCHAR self[1024];
        GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
        std::wstring command = L"\"" + std::wstring(self) + L"\" hold " + mode +
                               L" \"" + path + L"\" " + name;
        STARTUPINFOW startup = {sizeof(startup)};
        BOOL ok = CreateProcessW(nullptr, command.data(), nullptr, nullptr,
                                 FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                                 &startup, &process);
        Check(ok && WaitForSingleObject(ready, 15000) == WAIT_OBJECT_0,
              "a program with the file open starts");
        CloseHandle(ready);
    }
    ~Holder() {
        TerminateProcess(process.hProcess, 9);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    bool Running() {
        return WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT;
    }
};

const Program* Find(const Search& search, const Holder& holder) {
    for (const Program& program : search.programs) {
        if (program.pid == holder.process.dwProcessId) {
            return &program;
        }
    }
    return nullptr;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 5 && std::wstring(argv[1]) == L"hold") {
        return Hold(argv[2], argv[3], argv[4]);
    }
    fs::path folder = fs::temp_directory_path() /
                      (L"file_locks_test_" +
                       std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder / L"sub");
    std::vector<std::wstring> files;
    for (int i = 0; i < 1000; i++) {
        fs::path path = folder / (L"file " + std::to_wstring(i) + L".txt");
        std::ofstream(path) << i;
        files.push_back(path.wstring());
    }
    const std::wstring& file = files[700];
    std::atomic<bool> cancel{false};

    {
        size_t checked = 0;
        Search search{cancel, [&](size_t n) { checked += n; }, {}};
        FindUsers(files.data(), files.size(), search);
        Check(search.error == ERROR_SUCCESS, "checking works");
        Check(search.programs.empty(), "nothing uses files that aren't open");
        Check(checked == files.size(), "every file is counted once");
        Check(!IsHeld(file), "a file that isn't open can be moved");
    }
    {
        Holder holder(L"plain", file);
        size_t checked = 0;
        Search search{cancel, [&](size_t n) { checked += n; }, {}};
        ULONGLONG begin = GetTickCount64();
        FindUsers(files.data(), files.size(), search);
        printf("1000 files took %llu ms\n", GetTickCount64() - begin);
        const Program* program = Find(search, holder);
        Check(program, "a program is found among 1000 files");
        Check(checked == files.size(), "every file is still counted once");
        Check(IsHeld(file), "the file is held");
        if (program) {
            printf("name %ls, exe %ls\n", program->name.c_str(),
                   program->exe.c_str());
            Check(program->files.size() == 1 && program->files[0] == file,
                  "with the right file");
            Check(program->kind == Kind::NoWindow, "it has no window");
            Program other = *program;
            other.started.dwLowDateTime ^= 1;
            Check(!IsRunning(other), "another start time is another program");
            End(other);
            Check(holder.Running(), "and it isn't ended by mistake");
            Check(End(*program) == ERROR_SUCCESS && !holder.Running(),
                  "it can be ended");
            Check(!IsHeld(file), "and the file is free");
        }
    }
    {
        Holder holder(L"window", file);
        Holder second(L"plain", file);
        Search search{cancel, nullptr, {}};
        FindUsers(&file, 1, search);
        Check(search.programs.size() == 2, "both programs are found");
        const Program* program = Find(search, holder);
        Check(program && program->kind == Kind::Window, "one has a window");
        ULONGLONG begin = GetTickCount64();
        AskToClose(search.programs, cancel, 10000);
        printf("closing took %llu ms\n", GetTickCount64() - begin);
        Check(!holder.Running(), "it closes when asked");
        Check(GetTickCount64() - begin < 5000, "without waiting long");
        Check(second.Running(), "the one without a window is left alone");
    }
    {
        Holder holder(L"stubborn", file);
        Search search{cancel, nullptr, {}};
        FindUsers(&file, 1, search);
        const Program* program = Find(search, holder);
        AskToClose(search.programs, cancel, 3000);
        Check(program && IsRunning(*program), "one that won't close stays");
        Check(program && End(*program) == ERROR_SUCCESS && !holder.Running(),
              "and can be ended");
    }
    {
        Holder holder(L"lingering", file);
        Search search{cancel, nullptr, {}};
        FindUsers(&file, 1, search);
        ULONGLONG begin = GetTickCount64();
        AskToClose(search.programs, cancel, 10000,
                   [&] { return !IsHeld(file); });
        printf("closing took %llu ms\n", GetTickCount64() - begin);
        Check(!IsHeld(file), "one that stays without a window lets go");
        Check(holder.Running() && GetTickCount64() - begin < 2500,
              "and isn't waited for");
    }
    {
        HANDLE own = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
        Search search{cancel, nullptr, {}};
        FindUsers(&file, 1, search);
        Check(search.programs.size() == 1 &&
                  search.programs[0].kind == Kind::Self,
              "this program knows itself");
        Check(!search.programs.empty() &&
                  End(search.programs[0]) == ERROR_ACCESS_DENIED,
              "and doesn't end itself");
        CloseHandle(own);
    }
    {
        std::wstring sub = (folder / L"sub").wstring();
        Check(!IsHeld(sub), "a folder that isn't open can be moved");
        Holder holder(L"plain", sub);
        Check(IsHeld(sub), "one that a program has open can't");
    }
    {
        Program windows;
        DWORD pid = 0;
        GetWindowThreadProcessId(GetShellWindow(), &pid);
        if (pid) {  // explorer.exe
            windows.pid = pid;
            HANDLE process =
                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            FILETIME a, b, c;
            GetProcessTimes(process, &windows.started, &a, &b, &c);
            CloseHandle(process);
            Describe(windows, RmMainWindow, 0);
            Check(windows.kind == Kind::Explorer, "Explorer is left alone");
        }
    }

    fs::remove_all(folder);
    printf("%d failed\n", failures);
    return failures != 0;
}
