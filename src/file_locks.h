// Finding out which programs have a file open (Windows' Restart Manager),
// and closing them. Kept apart from the windows so it can be tested on its
// own.
#pragma once

#include <windows.h>
#include <restartmanager.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <functional>
#include <string>
#include <vector>

namespace filelocks {

// What DualPane can do about a program.
enum class Kind {
    Window,    // Has windows, so it can be asked to close
    NoWindow,  // Can only be ended
    Service,   // A Windows service: left alone
    Explorer,  // The desktop and taskbar: left alone
    System,    // Windows needs it: left alone
    NoAccess,  // Runs as administrator or as someone else
    Self,      // DualPane
};

struct Program {
    DWORD pid = 0;
    FILETIME started = {};  // With the pid, tells programs apart for good
    std::wstring name;      // "Microsoft Word"
    std::wstring exe;       // "WINWORD.EXE"
    Kind kind = Kind::NoWindow;
    std::vector<std::wstring> files;  // Which of the files it has open
};

inline bool SameProgram(const Program& a, const Program& b) {
    return a.pid == b.pid && CompareFileTime(&a.started, &b.started) == 0;
}

class Handle {
   public:
    explicit Handle(HANDLE handle) : handle_(handle) {}
    ~Handle() {
        if (*this) {
            CloseHandle(handle_);
        }
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const {
        return handle_ && handle_ != INVALID_HANDLE_VALUE;
    }
    HANDLE Get() const { return handle_; }

   private:
    HANDLE handle_;
};

// Whether something keeps this file or folder from being moved, renamed or
// deleted. Doesn't change it, or download a file that is only in the cloud.
inline bool IsHeld(const std::wstring& path) {
    Handle file(CreateFileW(
        path.c_str(), DELETE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    return !file && GetLastError() == ERROR_SHARING_VIOLATION;
}

// Opens the program's process, or nothing if it has closed since (Windows
// can give its number to another one).
inline HANDLE OpenProgram(const Program& program, DWORD access) {
    HANDLE process = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION,
                                 FALSE, program.pid);
    if (!process) {
        return nullptr;
    }
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user) ||
        CompareFileTime(&created, &program.started) != 0) {
        CloseHandle(process);
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    return process;
}

inline bool IsRunning(const Program& program) {
    Handle process(OpenProgram(program, SYNCHRONIZE));
    if (!process) {
        // Not being allowed to look isn't the same as closed.
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    return WaitForSingleObject(process.Get(), 0) == WAIT_TIMEOUT;
}

// The program's own windows, as on the taskbar. Store apps (such as Media
// Player and Photos) show theirs inside a frame that belongs to Windows.
inline std::vector<HWND> ProgramWindows(DWORD pid) {
    struct Search {
        DWORD pid;
        std::vector<HWND> windows;
    } search = {pid, {}};
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(param);
            if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) {
                return TRUE;
            }
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            WCHAR name[64] = {};
            GetClassNameW(window, name, ARRAYSIZE(name));
            if (wcscmp(name, L"ApplicationFrameWindow") == 0) {
                if (HWND core = FindWindowExW(window, nullptr,
                                              L"Windows.UI.Core.CoreWindow",
                                              nullptr)) {
                    GetWindowThreadProcessId(core, &owner);
                }
            }
            if (owner == search.pid) {
                search.windows.push_back(window);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.windows;
}

// Whether Windows would stop if this process did.
inline BOOL IsCritical(HANDLE process) {
    // Not in every MinGW header, so looked up here.
    using IsProcessCriticalFn = BOOL(WINAPI*)(HANDLE, PBOOL);
    static auto isProcessCritical =
        reinterpret_cast<IsProcessCriticalFn>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                           "IsProcessCritical")));
    BOOL critical = FALSE;
    return isProcessCritical && isProcessCritical(process, &critical) &&
           critical;
}

inline void Describe(Program& program, RM_APP_TYPE type, DWORD session) {
    DWORD ownSession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &ownSession);

    Handle process(OpenProgram(program, PROCESS_TERMINATE));
    bool denied = !process;
    BOOL critical = FALSE;
    {
        Handle query(process ? nullptr : OpenProgram(program, 0));
        HANDLE any = process ? process.Get() : query.Get();
        if (any) {
            WCHAR path[1024] = {};
            DWORD length = ARRAYSIZE(path);
            if (QueryFullProcessImageNameW(any, 0, path, &length)) {
                PCWSTR slash = wcsrchr(path, L'\\');
                program.exe = slash ? slash + 1 : path;
            }
            critical = IsCritical(any);
        }
    }
    if (program.name.empty()) {
        program.name = program.exe.empty()
                           ? L"Program " + std::to_wstring(program.pid)
                           : program.exe;
    }

    if (program.pid == GetCurrentProcessId()) {
        program.kind = Kind::Self;
    } else if (critical || program.pid <= 4) {
        program.kind = Kind::System;
    } else if (type == RmService) {
        program.kind = Kind::Service;
    } else if (type == RmExplorer ||
               _wcsicmp(program.exe.c_str(), L"explorer.exe") == 0) {
        program.kind = Kind::Explorer;
    } else if (denied || session != ownSession) {
        program.kind = Kind::NoAccess;
    } else if (type == RmCritical) {
        program.kind = Kind::System;
    } else {
        program.kind = ProgramWindows(program.pid).empty() ? Kind::NoWindow
                                                           : Kind::Window;
    }
}

// Asks Windows which programs have any of these files open. They have to be
// files: Windows can't say who has a folder open.
inline DWORD QueryUsers(const std::wstring* files,
                        size_t count,
                        std::vector<RM_PROCESS_INFO>& users) {
    users.clear();
    DWORD session = 0;
    WCHAR key[CCH_RM_SESSION_KEY + 1] = {};
    DWORD error = RmStartSession(&session, 0, key);
    if (error != ERROR_SUCCESS) {
        return error;
    }
    std::vector<LPCWSTR> names;
    for (size_t i = 0; i < count; i++) {
        names.push_back(files[i].c_str());
    }
    error = RmRegisterResources(session, static_cast<UINT>(count), names.data(),
                                0, nullptr, 0, nullptr);
    // The list can grow between asking how long it is and getting it.
    UINT size = 16;
    for (int attempt = 0; error == ERROR_SUCCESS && attempt < 6; attempt++) {
        users.assign(size, {});
        UINT needed = 0;
        UINT got = size;
        DWORD reasons = 0;
        error = RmGetList(session, &needed, &got, users.data(), &reasons);
        if (error == ERROR_MORE_DATA && attempt < 5) {
            size = needed + 8;
            error = ERROR_SUCCESS;
            continue;
        }
        users.resize(error == ERROR_SUCCESS ? got : 0);
        break;
    }
    RmEndSession(session);
    return error;
}

struct Search {
    const std::atomic<bool>& cancel;
    std::function<void(size_t)> checked;  // Files done
    std::vector<Program> programs;
    DWORD error = ERROR_SUCCESS;  // The first one, if any
    size_t failed = 0;            // Files Windows couldn't check
};

// Finds the programs using the files. Checks many at once, and only narrows
// it down to each file where there is something to find.
inline void FindUsers(const std::wstring* files, size_t count, Search& search) {
    constexpr size_t kBatch = 256;
    if (count == 0 || search.cancel) {
        return;
    }
    if (count > kBatch) {
        for (size_t i = 0; i < count; i += kBatch) {
            FindUsers(files + i, std::min(kBatch, count - i), search);
        }
        return;
    }
    std::vector<RM_PROCESS_INFO> users;
    DWORD error = QueryUsers(files, count, users);
    if (count > 1 && (error != ERROR_SUCCESS || !users.empty())) {
        size_t half = count / 2;
        FindUsers(files, half, search);
        FindUsers(files + half, count - half, search);
        return;
    }
    if (error != ERROR_SUCCESS) {
        search.failed++;
        if (search.error == ERROR_SUCCESS) {
            search.error = error;
        }
    }
    for (const RM_PROCESS_INFO& user : users) {
        Program program;
        program.pid = user.Process.dwProcessId;
        program.started = user.Process.ProcessStartTime;
        program.name = user.strAppName;
        auto known = std::find_if(
            search.programs.begin(), search.programs.end(),
            [&](const Program& p) { return SameProgram(p, program); });
        if (known == search.programs.end()) {
            Describe(program, user.ApplicationType, user.TSSessionId);
            search.programs.push_back(std::move(program));
            known = search.programs.end() - 1;
        }
        known->files.push_back(files[0]);
    }
    if (search.checked) {
        search.checked(count);
    }
}

// Asks the programs to close, as if their X had been clicked, and waits until
// they have or it's clear that they won't. A program that asks something
// first (such as whether to save) is brought to the front. With `enough`, it
// also stops once that is true and the programs' windows are gone: some stay
// running for a while without them.
inline void AskToClose(const std::vector<Program>& programs,
                       const std::atomic<bool>& cancel,
                       DWORD timeout = 120000,
                       const std::function<bool()>& enough = nullptr) {
    for (const Program& program : programs) {
        if (program.kind != Kind::Window || !IsRunning(program)) {
            continue;
        }
        for (HWND window : ProgramWindows(program.pid)) {
            // One that is disabled is already asking something.
            if (IsWindowEnabled(window)) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
        }
    }
    ULONGLONG begin = GetTickCount64();
    ULONGLONG hiddenSince = 0;
    const Program* shown = nullptr;
    while (!cancel && GetTickCount64() - begin < timeout) {
        Sleep(150);
        bool running = false;
        bool visible = false;
        const Program* waiting = nullptr;
        for (const Program& program : programs) {
            if (program.kind != Kind::Window || !IsRunning(program)) {
                continue;
            }
            running = true;
            if (!ProgramWindows(program.pid).empty()) {
                visible = true;
                if (!waiting) {
                    waiting = &program;
                }
            }
        }
        if (!running) {
            return;
        }
        ULONGLONG now = GetTickCount64();
        if (!visible) {
            if (enough && enough()) {
                return;
            }
            // Closed its windows but stays on in the background.
            if (!hiddenSince) {
                hiddenSince = now;
            } else if (now - hiddenSince > 3000) {
                return;
            }
            continue;
        }
        hiddenSince = 0;
        if (now - begin > 1200 && waiting != shown) {
            shown = waiting;
            std::vector<HWND> windows = ProgramWindows(waiting->pid);
            HWND front = windows.empty() ? nullptr : windows[0];
            for (HWND window : windows) {
                HWND popup = GetLastActivePopup(window);
                if (popup && popup != window) {  // Its question
                    front = popup;
                    break;
                }
            }
            if (front) {
                SetForegroundWindow(front);
            }
        }
    }
}

// Ends a program without letting it save. Never one that is left alone.
inline DWORD End(const Program& program) {
    if (program.kind != Kind::Window && program.kind != Kind::NoWindow) {
        return ERROR_ACCESS_DENIED;
    }
    Handle process(OpenProgram(program, PROCESS_TERMINATE | SYNCHRONIZE));
    if (!process) {
        return IsRunning(program) ? ERROR_ACCESS_DENIED : ERROR_SUCCESS;
    }
    if (!TerminateProcess(process.Get(), 1)) {
        DWORD error = GetLastError();
        return IsRunning(program) ? error : ERROR_SUCCESS;
    }
    return WaitForSingleObject(process.Get(), 5000) == WAIT_OBJECT_0
               ? ERROR_SUCCESS
               : ERROR_TIMEOUT;
}

}  // namespace filelocks
