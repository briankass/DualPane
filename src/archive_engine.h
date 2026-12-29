// Reads and makes archives with 7-Zip's code. The rest of DualPane only sees this, so
// that 7-Zip's own headers stay in archive_engine.cpp.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "archive_paths.h"

namespace archive {

enum class Status {
    Ok,
    Cancelled,
    NeedPassword,
    WrongPassword,
    NotFound,
    InUse,
    NoAccess,     // Reading the archive
    NotArchive,   // Or too damaged to open
    Damaged,
    MissingPart,  // One of the pieces isn't there
    Unsupported,  // Made in a way this can't unpack
    DiskFull,
    CantWrite,
    Failed,
};

// Hears how far it is; returning false stops it. Called from other threads.
using Progress = std::function<bool(uint64_t done, uint64_t total)>;

// Something to extract, and the whole path it gets on disk.
struct Want {
    uint32_t index = 0;
    std::wstring to;
};

struct Problem {
    std::wstring path;
    Status why = Status::Failed;
};

struct Extracted {
    // Ok also if some files had problems; those are listed.
    Status status = Status::Ok;
    size_t files = 0;
    std::vector<Problem> problems;
};

// An open archive. Only one thread at a time can use it.
class Reader {
   public:
    virtual ~Reader() = default;
    virtual const std::vector<Entry>& Entries() const = 0;
    // Whether files are packed together, so that getting one out means reading
    // others too.
    virtual bool Solid() const = 0;
    virtual const std::wstring& Format() const = 0;
    // The files are made new, with folders for them as needed. `zone` is
    // written to each, if it isn't empty: Windows' mark for downloads.
    virtual Extracted Extract(std::vector<Want> wanted,
                              const std::wstring& password,
                              const std::string& zone,
                              const Progress& progress) = 0;
};

// `scratch` is a folder for the TAR in a file like .tar.gz, which has to be
// unpacked before one can look into it.
Status Open(const std::wstring& path,
            const std::wstring& password,
            const std::wstring& scratch,
            const Progress& progress,
            std::unique_ptr<Reader>& reader);

enum class Kind { Zip, SevenZip };

struct Created {
    // Ok also if some files couldn't be read; those are listed.
    Status status = Status::Ok;
    size_t files = 0;
    size_t folders = 0;
    int links = 0;  // Left out
    std::vector<Problem> problems;
};

// Puts files and folders into a new archive, at a path where nothing is yet.
// Unless the result is Ok, nothing is left there. A password also hides the
// names in a 7z; ZIP can't do that.
Created Create(const std::vector<std::wstring>& paths,
               const std::wstring& to,
               Kind kind,
               const std::wstring& password,
               const Progress& progress);

}  // namespace archive
