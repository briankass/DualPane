// Checksums, comparing files byte by byte, and quoting folder names for
// terminals. Kept apart from the windows so it can be tested on its own.
#pragma once

#include <windows.h>
#include <bcrypt.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace filecheck {

constexpr DWORD kChunk = 1024 * 1024;

// Files that are only in the cloud (OneDrive and similar): reading one
// downloads it.
constexpr DWORD kOnlineOnlyAttributes =
    0x00001000 /* OFFLINE */ | 0x00040000 /* RECALL_ON_OPEN */ |
    0x00400000 /* RECALL_ON_DATA_ACCESS */;

class File {
   public:
    explicit File(const std::wstring& path)
        : handle_(CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {
        error_ = Ok() ? ERROR_SUCCESS : GetLastError();
    }
    ~File() {
        if (Ok()) {
            CloseHandle(handle_);
        }
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool Ok() const { return handle_ != INVALID_HANDLE_VALUE; }
    HANDLE Get() const { return handle_; }
    DWORD Error() const { return error_; }
    uint64_t Size() const {
        LARGE_INTEGER size = {};
        return GetFileSizeEx(handle_, &size) ? size.QuadPart : 0;
    }
    // Fills the buffer unless the file ends first.
    bool Read(std::vector<BYTE>& buffer, DWORD& got) {
        got = 0;
        while (got < buffer.size()) {
            DWORD read = 0;
            if (!ReadFile(handle_, buffer.data() + got,
                          static_cast<DWORD>(buffer.size()) - got, &read,
                          nullptr)) {
                error_ = GetLastError();
                return false;
            }
            if (read == 0) {
                break;
            }
            got += read;
        }
        return true;
    }

   private:
    HANDLE handle_;
    DWORD error_ = ERROR_SUCCESS;
};

using Progress = std::function<void(uint64_t bytesJustRead)>;

enum class HashResult { Done, Cancelled, Failed };

// The file's checksum in lowercase hex.
inline HashResult HashFile(const std::wstring& path,
                           PCWSTR algorithmName,
                           const std::atomic<bool>& cancel,
                           const Progress& progress,
                           std::wstring& hex,
                           DWORD& error) {
    hex.clear();
    File file(path);
    if (!file.Ok()) {
        error = file.Error();
        return HashResult::Failed;
    }
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    HashResult result = HashResult::Failed;
    error = ERROR_NOT_SUPPORTED;
    DWORD length = 0, used = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, algorithmName, nullptr, 0) ==
            0 &&
        BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
                          reinterpret_cast<PUCHAR>(&length), sizeof(length),
                          &used, 0) == 0 &&
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<BYTE> buffer(kChunk);
        for (;;) {
            if (cancel) {
                result = HashResult::Cancelled;
                break;
            }
            DWORD got = 0;
            if (!file.Read(buffer, got)) {
                error = file.Error();
                break;
            }
            if (got && BCryptHashData(hash, buffer.data(), got, 0) != 0) {
                break;
            }
            if (progress && got) {
                progress(got);
            }
            if (got < buffer.size()) {
                std::vector<UCHAR> digest(length);
                if (BCryptFinishHash(hash, digest.data(), length, 0) == 0) {
                    for (UCHAR byte : digest) {
                        hex += L"0123456789abcdef"[byte >> 4];
                        hex += L"0123456789abcdef"[byte & 15];
                    }
                    result = HashResult::Done;
                }
                break;
            }
        }
    }
    if (hash) {
        BCryptDestroyHash(hash);
    }
    if (algorithm) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    return result;
}

enum class Compared {
    Same,           // Every byte matches
    SameFile,       // Two names for one file on disk
    DifferentSize,
    Different,      // At `offset`
    Cancelled,
    Failed,
};

struct Comparison {
    Compared result = Compared::Failed;
    uint64_t offset = 0;  // Of the first difference
    uint64_t sizeA = 0;
    uint64_t sizeB = 0;
    DWORD error = 0;
    bool failedOnB = false;
};

inline Comparison CompareFiles(const std::wstring& pathA,
                               const std::wstring& pathB,
                               const std::atomic<bool>& cancel,
                               const Progress& progress) {
    Comparison c;
    File a(pathA);
    File b(pathB);
    if (!a.Ok() || !b.Ok()) {
        c.failedOnB = a.Ok();
        c.error = a.Ok() ? b.Error() : a.Error();
        return c;
    }
    c.sizeA = a.Size();
    c.sizeB = b.Size();
    BY_HANDLE_FILE_INFORMATION infoA = {}, infoB = {};
    if (GetFileInformationByHandle(a.Get(), &infoA) &&
        GetFileInformationByHandle(b.Get(), &infoB) &&
        (infoA.nFileIndexHigh || infoA.nFileIndexLow) &&
        infoA.dwVolumeSerialNumber == infoB.dwVolumeSerialNumber &&
        infoA.nFileIndexHigh == infoB.nFileIndexHigh &&
        infoA.nFileIndexLow == infoB.nFileIndexLow) {
        c.result = Compared::SameFile;
        return c;
    }
    if (c.sizeA != c.sizeB) {
        c.result = Compared::DifferentSize;
        return c;
    }
    std::vector<BYTE> bufferA(kChunk), bufferB(kChunk);
    uint64_t position = 0;
    for (;;) {
        if (cancel) {
            c.result = Compared::Cancelled;
            return c;
        }
        DWORD gotA = 0, gotB = 0;
        if (!a.Read(bufferA, gotA)) {
            c.error = a.Error();
            return c;
        }
        if (!b.Read(bufferB, gotB)) {
            c.error = b.Error();
            c.failedOnB = true;
            return c;
        }
        DWORD common = gotA < gotB ? gotA : gotB;
        if (memcmp(bufferA.data(), bufferB.data(), common) != 0 ||
            gotA != gotB) {
            DWORD i = 0;
            while (i < common && bufferA[i] == bufferB[i]) {
                i++;
            }
            c.offset = position + i;
            c.result = Compared::Different;
            return c;
        }
        position += gotA;
        if (progress && gotA) {
            progress(gotA);
        }
        if (gotA < bufferA.size()) {
            c.result = Compared::Same;
            return c;
        }
    }
}

////////////////////////////////////////////////////////////////////////////////
// Finding a checksum in copied text

struct Checksum {
    std::wstring hex;             // Lowercase; empty if none was found
    PCWSTR algorithm = nullptr;   // For BCrypt
    PCWSTR name = nullptr;        // "SHA-256"
    bool ambiguous = false;       // Several, and none is clearly this file's
};

inline bool IsHexDigit(WCHAR c) {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') ||
           (c >= L'A' && c <= L'F');
}

inline bool IsWordCharacter(WCHAR c) {
    return IsCharAlphaNumericW(c) || c == L'_';
}

inline bool ChecksumKind(size_t length, Checksum& out) {
    switch (length) {
        case 32: out.algorithm = BCRYPT_MD5_ALGORITHM; out.name = L"MD5"; break;
        case 40: out.algorithm = BCRYPT_SHA1_ALGORITHM; out.name = L"SHA-1"; break;
        case 64: out.algorithm = BCRYPT_SHA256_ALGORITHM; out.name = L"SHA-256"; break;
        case 96: out.algorithm = BCRYPT_SHA384_ALGORITHM; out.name = L"SHA-384"; break;
        case 128: out.algorithm = BCRYPT_SHA512_ALGORITHM; out.name = L"SHA-512"; break;
        default: return false;
    }
    return true;
}

inline std::wstring Lower(std::wstring text) {
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

// Whether a line has the file name in it, not as part of a longer name.
inline bool MentionsFile(const std::wstring& lowerLine,
                         const std::wstring& lowerName) {
    if (lowerName.empty()) {
        return false;
    }
    for (size_t at = lowerLine.find(lowerName); at != std::wstring::npos;
         at = lowerLine.find(lowerName, at + 1)) {
        size_t end = at + lowerName.size();
        WCHAR before = at ? lowerLine[at - 1] : L' ';
        WCHAR after = end < lowerLine.size() ? lowerLine[end] : L' ';
        // "x.zip.sig" is another file, but "x.zip." can end a sentence.
        bool longerAfter =
            IsWordCharacter(after) || after == L'-' ||
            (after == L'.' && end + 1 < lowerLine.size() &&
             IsWordCharacter(lowerLine[end + 1]));
        if (!IsWordCharacter(before) && before != L'-' && before != L'.' &&
            !longerAfter) {
            return true;
        }
    }
    return false;
}

// Finds the checksum for a file in text copied from a website or a checksum
// list. A line naming the file wins; then the strongest kind of checksum.
inline Checksum FindChecksum(const std::wstring& text,
                             const std::wstring& fileName) {
    std::vector<std::wstring> all, named;
    std::wstring lowerName = Lower(fileName);
    auto add = [](std::vector<std::wstring>& list, const std::wstring& hex) {
        for (const std::wstring& known : list) {
            if (known == hex) {
                return;
            }
        }
        list.push_back(hex);
    };
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find_first_of(L"\r\n", start);
        if (end == std::wstring::npos) {
            end = text.size();
        }
        std::wstring line = Lower(text.substr(start, end - start));
        start = end + 1;
        bool mentions = MentionsFile(line, lowerName);
        for (size_t i = 0; i < line.size();) {
            if (!IsWordCharacter(line[i])) {
                i++;
                continue;
            }
            size_t wordEnd = i;
            bool hex = true;
            while (wordEnd < line.size() && IsWordCharacter(line[wordEnd])) {
                hex = hex && IsHexDigit(line[wordEnd]);
                wordEnd++;
            }
            Checksum kind;
            if (hex && ChecksumKind(wordEnd - i, kind)) {
                std::wstring found = line.substr(i, wordEnd - i);
                add(all, found);
                if (mentions) {
                    add(named, found);
                }
            }
            i = wordEnd;
        }
    }
    const std::vector<std::wstring>& from = named.empty() ? all : named;
    Checksum result;
    int count = 0;
    for (const std::wstring& hex : from) {
        if (hex.size() > result.hex.size()) {
            result.hex = hex;
            count = 1;
        } else if (hex.size() == result.hex.size()) {
            count++;
        }
    }
    if (count > 1) {
        result.hex.clear();
        result.ambiguous = true;
    } else if (count == 1) {
        ChecksumKind(result.hex.size(), result);
    }
    return result;
}

////////////////////////////////////////////////////////////////////////////////
// Folder names in commands

// A PowerShell 'string'. PowerShell also takes curly quotes as quotes, so a
// folder name with one could otherwise end the string and run what follows.
inline std::wstring PowerShellString(const std::wstring& text) {
    std::wstring quoted = L"'";
    for (WCHAR c : text) {
        quoted += c;
        if (c == L'\'' || (c >= 0x2018 && c <= 0x201B)) {
            quoted += c;
        }
    }
    return quoted + L"'";
}

// Windows Terminal reads ";" as the start of another command.
inline std::wstring TerminalPath(const std::wstring& text) {
    std::wstring escaped;
    for (WCHAR c : text) {
        if (c == L';') {
            escaped += L'\\';
        }
        escaped += c;
    }
    return escaped;
}

}  // namespace filecheck
