// Finding identical files. Kept apart from the windows so it can be tested
// on its own.
#pragma once

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "file_check.h"

namespace duplicates {

struct Item {
    std::wstring path;
    uint64_t size = 0;
    uint64_t modified = 0;
    DWORD attributes = 0;
};

// Files with the same contents: always two or more.
struct Group {
    uint64_t size = 0;
    std::vector<Item> files;
};

struct Result {
    std::vector<Group> groups;  // The most wasted space first
    size_t unreadable = 0;
    size_t onlineOnly = 0;  // Not checked, as that would download them
};

// Reported while working: how much there is to read at most, and how much of
// that is done or turned out not to be needed.
struct Progress {
    std::function<void(uint64_t)> total;
    std::function<void(uint64_t)> done;
};

// The folder's real place: the same for a mapped drive and its network path,
// or for a folder and a link to it. Empty if it can't be opened.
inline std::wstring FinalPath(const std::wstring& folder) {
    HANDLE handle = CreateFileW(
        folder.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return L"";
    }
    std::wstring path(32768, L'\0');
    DWORD length = GetFinalPathNameByHandleW(
        handle, path.data(), static_cast<DWORD>(path.size()), 0);
    CloseHandle(handle);
    path.resize(length < path.size() ? length : 0);
    return path;
}

// Whether a folder is another one, or somewhere inside it.
inline bool IsWithin(const std::wstring& folder, const std::wstring& parent) {
    std::wstring base = parent;
    while (!base.empty() && base.back() == L'\\') {
        base.pop_back();
    }
    return !base.empty() && folder.size() >= base.size() &&
           _wcsnicmp(folder.c_str(), base.c_str(), base.size()) == 0 &&
           (folder.size() == base.size() || folder[base.size()] == L'\\');
}

// Leaves out folders that are inside another one, so no file is seen twice.
inline std::vector<std::wstring> SeparateFolders(
    const std::vector<std::wstring>& folders) {
    std::vector<std::pair<std::wstring, std::wstring>> kept;  // Path, real path
    for (const std::wstring& folder : folders) {
        std::wstring real = FinalPath(folder);
        if (real.empty()) {
            real = folder;
        }
        if (std::any_of(kept.begin(), kept.end(), [&](const auto& other) {
                return IsWithin(real, other.second);
            })) {
            continue;
        }
        std::erase_if(kept, [&](const auto& other) {
            return IsWithin(other.second, real);
        });
        kept.push_back({folder, real});
    }
    std::vector<std::wstring> result;
    for (const auto& entry : kept) {
        result.push_back(entry.first);
    }
    return result;
}

namespace detail {

constexpr DWORD kEdge = 64 * 1024;  // Read at each end of a file at first

class Sha256 {
   public:
    Sha256() {
        BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM,
                                    nullptr, 0);
    }
    ~Sha256() {
        if (algorithm_) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
        }
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    // Empty if it didn't work.
    std::string Hash(const std::vector<BYTE>& data, size_t size) {
        BCRYPT_HASH_HANDLE hash = nullptr;
        std::string digest(32, '\0');
        bool ok =
            algorithm_ &&
            BCryptCreateHash(algorithm_, &hash, nullptr, 0, nullptr, 0, 0) ==
                0 &&
            BCryptHashData(hash, const_cast<PUCHAR>(data.data()),
                           static_cast<ULONG>(size), 0) == 0 &&
            BCryptFinishHash(hash, reinterpret_cast<PUCHAR>(digest.data()), 32,
                             0) == 0;
        if (hash) {
            BCryptDestroyHash(hash);
        }
        return ok ? digest : std::string();
    }

   private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
};

// Which file on which disk this is. Two names for one file (hard links) have
// the same one: deleting either frees nothing.
using Identity = std::tuple<DWORD, DWORD, DWORD>;

struct Candidate {
    const Item* item;
    std::string edges;
};

// Reads the start and end of the file. For small files that is all of it.
inline bool ReadEdges(const Item& item, Sha256& sha, std::string& edges,
                      Identity& identity, bool& hasIdentity) {
    filecheck::File file(item.path);
    if (!file.Ok() || file.Size() != item.size) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info = {};
    hasIdentity = GetFileInformationByHandle(file.Get(), &info) &&
                  (info.nFileIndexHigh || info.nFileIndexLow);
    identity = {info.dwVolumeSerialNumber, info.nFileIndexHigh,
                info.nFileIndexLow};

    bool small = item.size <= 2 * kEdge;
    std::vector<BYTE> buffer(small ? static_cast<size_t>(item.size) : kEdge);
    DWORD got = 0;
    if (!file.Read(buffer, got) || got != buffer.size()) {
        return false;
    }
    if (!small) {
        std::vector<BYTE> end(kEdge);
        LARGE_INTEGER at;
        at.QuadPart = static_cast<LONGLONG>(item.size - kEdge);
        if (!SetFilePointerEx(file.Get(), at, nullptr, FILE_BEGIN) ||
            !file.Read(end, got) || got != end.size()) {
            return false;
        }
        buffer.insert(buffer.end(), end.begin(), end.end());
    }
    edges = sha.Hash(buffer, buffer.size());
    return !edges.empty();
}

}  // namespace detail

// Finds the files that are the same, byte for byte (by SHA-256). Compares
// sizes first, then both ends of the files, and only reads whole files that
// still look the same.
inline Result Find(const std::vector<Item>& items,
                   const std::atomic<bool>& cancel,
                   const Progress& progress) {
    using namespace detail;
    Result result;
    std::map<uint64_t, std::vector<const Item*>> sizes;
    for (const Item& item : items) {
        if (item.size == 0) {
            continue;  // Empty files are all the same
        }
        if (item.attributes & filecheck::kOnlineOnlyAttributes) {
            result.onlineOnly++;
            continue;
        }
        sizes[item.size].push_back(&item);
    }
    std::erase_if(sizes, [](const auto& e) { return e.second.size() < 2; });

    uint64_t total = 0;
    for (const auto& [size, same] : sizes) {
        total += size * same.size();
    }
    auto done = [&](uint64_t bytes) {
        if (progress.done) {
            progress.done(bytes);
        }
    };
    if (progress.total) {
        progress.total(total);
    }

    Sha256 sha;
    for (const auto& [size, same] : sizes) {
        std::map<std::string, std::vector<const Item*>> byEdges;
        std::set<Identity> seen;
        for (const Item* item : same) {
            if (cancel) {
                return result;
            }
            std::string edges;
            Identity identity;
            bool hasIdentity = false;
            if (!ReadEdges(*item, sha, edges, identity, hasIdentity)) {
                result.unreadable++;
                done(size);
            } else if (hasIdentity && !seen.insert(identity).second) {
                done(size);  // Another name for a file that is already there
            } else {
                byEdges[edges].push_back(item);
            }
        }
        for (const auto& [edges, alike] : byEdges) {
            std::map<std::wstring, std::vector<const Item*>> byHash;
            if (alike.size() < 2 || size <= 2 * kEdge) {
                byHash[L""] = alike;
                done(size * alike.size());
            } else {
                for (const Item* item : alike) {
                    std::wstring hex;
                    DWORD error = 0;
                    uint64_t read = 0;
                    auto outcome = filecheck::HashFile(
                        item->path, BCRYPT_SHA256_ALGORITHM, cancel,
                        [&](uint64_t bytes) {
                            read += bytes;
                            done(bytes);
                        },
                        hex, error);
                    if (outcome == filecheck::HashResult::Cancelled) {
                        return result;
                    }
                    if (outcome != filecheck::HashResult::Done ||
                        read != size) {
                        result.unreadable++;
                        done(size > read ? size - read : 0);
                        continue;
                    }
                    byHash[hex].push_back(item);
                }
            }
            for (const auto& [hex, equal] : byHash) {
                if (equal.size() < 2) {
                    continue;
                }
                Group group;
                group.size = size;
                for (const Item* item : equal) {
                    group.files.push_back(*item);
                }
                result.groups.push_back(std::move(group));
            }
        }
    }
    std::stable_sort(result.groups.begin(), result.groups.end(),
                     [](const Group& a, const Group& b) {
                         return a.size * (a.files.size() - 1) >
                                b.size * (b.files.size() - 1);
                     });
    return result;
}

// Whether the file is still as it was when it was compared.
inline bool Unchanged(const Item& item) {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard,
                              &data)) {
        return false;
    }
    uint64_t size =
        (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    uint64_t modified =
        (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
        data.ftLastWriteTime.dwLowDateTime;
    return size == item.size && modified == item.modified;
}

// Keeps a file from being deleted, moved or changed while this exists. Even
// if a copy turns out to be the same file under another name, it stays.
class Keeper {
   public:
    explicit Keeper(const Item& item)
        : handle_(CreateFileW(item.path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, 0, nullptr)) {
        if (Ok() && !Unchanged(item)) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
    }
    ~Keeper() {
        if (Ok()) {
            CloseHandle(handle_);
        }
    }
    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;
    bool Ok() const { return handle_ != INVALID_HANDLE_VALUE; }

   private:
    HANDLE handle_;
};

// What can go: the chosen files that are unchanged, in groups where one that
// isn't chosen is still there. `keepers` has to exist until they're gone.
inline std::vector<Item> SafeToDelete(
    const std::vector<Group>& groups,
    const std::vector<std::vector<bool>>& chosen,
    std::vector<std::unique_ptr<Keeper>>& keepers) {
    std::vector<Item> safe;
    for (size_t i = 0; i < groups.size(); i++) {
        const Group& group = groups[i];
        if (std::find(chosen[i].begin(), chosen[i].end(), true) ==
            chosen[i].end()) {
            continue;
        }
        bool kept = false;
        for (size_t j = 0; j < group.files.size() && !kept; j++) {
            if (!chosen[i][j]) {
                auto keeper = std::make_unique<Keeper>(group.files[j]);
                if (keeper->Ok()) {
                    kept = true;
                    keepers.push_back(std::move(keeper));
                }
            }
        }
        if (!kept) {
            continue;
        }
        for (size_t j = 0; j < group.files.size(); j++) {
            if (chosen[i][j] && Unchanged(group.files[j])) {
                safe.push_back(group.files[j]);
            }
        }
    }
    return safe;
}

// Not just out of reach, as when a network drive disconnects.
inline bool IsGone(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
           GetLastError() == ERROR_FILE_NOT_FOUND;
}

// Network drives and most USB sticks have no Recycle Bin: Windows deletes
// files there for good.
inline bool HasRecycleBin(const std::wstring& path) {
    if (path.compare(0, 2, L"\\\\") == 0) {
        return false;
    }
    WCHAR root[MAX_PATH] = {};
    if (!GetVolumePathNameW(path.c_str(), root, ARRAYSIZE(root))) {
        return false;
    }
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

// Moves files to the Recycle Bin, or deletes them for good. `sink` hears what
// happens to each.
inline HRESULT DeleteFiles(HWND owner,
                           const std::vector<std::wstring>& paths,
                           bool recycle,
                           IFileOperationProgressSink* sink = nullptr) {
    if (paths.empty()) {
        return S_OK;
    }
    IFileOperation* operation = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&operation));
    if (FAILED(hr)) {
        return hr;
    }
    operation->SetOwnerWindow(owner);
    // Windows still warns if it can't use the Recycle Bin after all, for
    // example because it's turned off or a file is too large for it.
    constexpr DWORD kAddUndoRecord = 0x20000000;  // FOFX_ADDUNDORECORD
    DWORD flags = FOF_NOCONFIRMATION;
    if (recycle) {
        flags |= FOF_ALLOWUNDO | FOF_WANTNUKEWARNING | kAddUndoRecord;
    }
    hr = operation->SetOperationFlags(flags);
    int queued = 0;
    for (const std::wstring& path : paths) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(hr) &&
            SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                                                  IID_PPV_ARGS(&item)))) {
            queued += SUCCEEDED(operation->DeleteItem(item, nullptr));
            item->Release();
        }
    }
    DWORD cookie = 0;
    if (sink) {
        operation->Advise(sink, &cookie);
    }
    if (queued) {
        hr = operation->PerformOperations();
    }
    operation->Release();
    return hr;
}

}  // namespace duplicates
