// Adding up how much space folders take. Kept apart from the windows so it
// can be tested on its own.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace foldersizes {

struct FileEntry {
    std::wstring path;
    uint64_t size = 0;
    bool onlineOnly = false;  // In the cloud: takes no space here
};

struct Node {
    std::wstring path;
    int parent = -1;
    std::vector<int> children;  // Folders directly in it
    // With everything inside:
    uint64_t size = 0;
    uint64_t files = 0;
    uint64_t folders = 0;
    uint64_t onlineOnly = 0;  // Files
    uint64_t unreadable = 0;  // Folders Windows doesn't let us look in
};

// Folders come before what's in them; the first one is where it started.
using Tree = std::vector<Node>;

inline std::wstring Join(const std::wstring& folder, const std::wstring& name) {
    return !folder.empty() && folder.back() == L'\\' ? folder + name
                                                     : folder + L"\\" + name;
}

// Lists a folder, hidden and system files included. Leaves out links to other
// folders, whose contents are somewhere else. Returns false if it can't be
// read.
inline bool List(const std::wstring& folder,
                 std::vector<FileEntry>& files,
                 std::vector<std::wstring>& folders) {
    // This form works for paths of any length.
    std::wstring pattern = Join(folder, L"*");
    if (pattern.compare(0, 4, L"\\\\?\\") != 0) {
        pattern = pattern.compare(0, 2, L"\\\\") == 0
                      ? L"\\\\?\\UNC" + pattern.substr(1)
                      : L"\\\\?\\" + pattern;
    }
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data,
                                   FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;  // An empty drive
    }
    do {
        std::wstring name = data.cFileName;
        if (name == L"." || name == L"..") {
            continue;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            // OneDrive's folders are marked too, but aren't links.
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                IsReparseTagNameSurrogate(data.dwReserved0)) {
                continue;
            }
            folders.push_back(Join(folder, name));
        } else {
            FileEntry file;
            file.path = Join(folder, name);
            file.onlineOnly =
                data.dwFileAttributes & (0x00001000 /* OFFLINE */ | 0x00040000 /* RECALL_ON_OPEN */ |
                                         0x00400000 /* RECALL_ON_DATA_ACCESS */);
            if (!file.onlineOnly) {
                file.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) |
                            data.nFileSizeLow;
            }
            files.push_back(std::move(file));
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return true;
}

// Measures the folders, and everything in them, as parts of one whole. With a
// single folder, that is the first of the tree. With several, or with files,
// the first has an empty path and holds them.
inline Tree Measure(const std::vector<std::wstring>& folders,
                    const std::vector<FileEntry>& files,
                    const std::atomic<bool>& cancel,
                    const std::function<void(uint64_t)>& filesSeen) {
    Tree tree(1);
    auto addFile = [](Node& node, const FileEntry& file) {
        node.files++;
        node.size += file.size;
        node.onlineOnly += file.onlineOnly;
    };
    size_t next = 0;
    if (folders.size() == 1 && files.empty()) {
        tree[0].path = folders[0];
    } else {
        for (const FileEntry& file : files) {
            addFile(tree[0], file);
        }
        for (const std::wstring& folder : folders) {
            tree[0].children.push_back(static_cast<int>(tree.size()));
            Node node;
            node.path = folder;
            node.parent = 0;
            tree.push_back(std::move(node));
        }
        next = 1;
    }
    for (; next < tree.size() && !cancel; next++) {
        std::vector<FileEntry> inside;
        std::vector<std::wstring> deeper;
        if (!List(tree[next].path, inside, deeper)) {
            tree[next].unreadable++;
        }
        for (const FileEntry& file : inside) {
            addFile(tree[next], file);
        }
        for (std::wstring& path : deeper) {
            tree[next].children.push_back(static_cast<int>(tree.size()));
            Node node;
            node.path = std::move(path);
            node.parent = static_cast<int>(next);
            tree.push_back(std::move(node));
        }
        if (filesSeen && !inside.empty()) {
            filesSeen(inside.size());
        }
    }
    // What's inside comes later in the tree, so adding up from the end works.
    for (size_t i = tree.size(); i-- > 1;) {
        Node& parent = tree[tree[i].parent];
        parent.size += tree[i].size;
        parent.files += tree[i].files;
        parent.folders += tree[i].folders + 1;
        parent.onlineOnly += tree[i].onlineOnly;
        parent.unreadable += tree[i].unreadable;
    }
    return tree;
}

}  // namespace foldersizes
