// See archive_engine.h. 7-Zip is by Igor Pavlov, www.7-zip.org; the license is
// the GNU LGPL, with a restriction for the RAR code (see tools/7zip.sh).
#include "Common/MyWindows.h"

// This makes the next headers define the ids of the interfaces, for all of
// 7-Zip's code, so it needs those DualPane doesn't use itself too.
#include "Common/MyInitGuid.h"

#include "Common/MyCom.h"

#include "7zip/Archive/IArchive.h"
#include "7zip/ICoder.h"
#include "7zip/IPassword.h"

Z7_DEFINE_GUID(CLSID_CArchiveHandler, k_7zip_GUID_Data1, k_7zip_GUID_Data2,
               k_7zip_GUID_Data3_Common, 0x10, 0, 0, 0x01, 0x10, 0, 0, 0);

#include "archive_engine.h"

#include <atomic>
#include <map>
#include <mutex>
#include <set>

STDAPI CreateArchiver(const GUID* clsid, const GUID* iid, void** object);
STDAPI GetHandlerProperty2(UInt32 format, PROPID id, PROPVARIANT* value);
STDAPI GetNumberOfFormats(UINT32* count);

namespace archive {
namespace {

// Also for paths longer than Windows usually takes.
std::wstring Long(const std::wstring& path) {
    if (path.size() < 240 || path.compare(0, 4, L"\\\\?\\") == 0) {
        return path;
    }
    if (path.compare(0, 2, L"\\\\") == 0) {
        return L"\\\\?\\UNC" + path.substr(1);
    }
    return L"\\\\?\\" + path;
}

struct Value : PROPVARIANT {
    Value() { ::memset(static_cast<PROPVARIANT*>(this), 0, sizeof(PROPVARIANT)); }
    ~Value() { VariantClear(reinterpret_cast<VARIANT*>(this)); }
    Value(const Value&) = delete;
    Value& operator=(const Value&) = delete;

    std::wstring Text() const {
        return vt == VT_BSTR && bstrVal
                   ? std::wstring(bstrVal, SysStringLen(bstrVal))
                   : L"";
    }
    bool Yes() const { return vt == VT_BOOL && boolVal != VARIANT_FALSE; }
    bool Number(uint64_t& number) const {
        switch (vt) {
            case VT_UI1: number = bVal; return true;
            case VT_UI2: number = uiVal; return true;
            case VT_UI4: number = ulVal; return true;
            case VT_UI8: number = uhVal.QuadPart; return true;
            case VT_I8:
                number = static_cast<uint64_t>(hVal.QuadPart);
                return hVal.QuadPart >= 0;
        }
        return false;
    }
};

Status StatusOf(DWORD error) {
    switch (error) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return Status::NotFound;
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return Status::InUse;
        case ERROR_ACCESS_DENIED:
            return Status::NoAccess;
    }
    return Status::Failed;
}

struct Piece {
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t start = 0;
    uint64_t size = 0;
};

// Reads a file, or several one after another as if they were one. Others may
// rename or delete the file meanwhile.
Z7_CLASS_IMP_COM_2(
  FileReader
  , IInStream
  , IStreamGetSize
)
  Z7_IFACE_COM7_IMP(ISequentialInStream)
   public:
    ~FileReader() {
        for (const Piece& piece : pieces_) {
            CloseHandle(piece.file);
        }
    }

    DWORD Add(const std::wstring& path, bool deleteAfter) {
        Piece piece;
        piece.file = CreateFileW(
            Long(path).c_str(), GENERIC_READ | (deleteAfter ? DELETE : 0),
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | (deleteAfter ? FILE_FLAG_DELETE_ON_CLOSE : 0),
            nullptr);
        LARGE_INTEGER size = {};
        if (piece.file == INVALID_HANDLE_VALUE) {
            return GetLastError();
        }
        if (!GetFileSizeEx(piece.file, &size)) {
            DWORD error = GetLastError();
            CloseHandle(piece.file);
            return error;
        }
        piece.start = size_;
        piece.size = static_cast<uint64_t>(size.QuadPart);
        size_ += piece.size;
        pieces_.push_back(piece);
        return ERROR_SUCCESS;
    }

   private:
    std::vector<Piece> pieces_;
    uint64_t size_ = 0;
    uint64_t at_ = 0;
};

Z7_COM7F_IMF(FileReader::Read(void* data, UInt32 size, UInt32* processed)) {
    if (processed) {
        *processed = 0;
    }
    if (size == 0) {
        return S_OK;
    }
    for (const Piece& piece : pieces_) {
        if (at_ < piece.start || at_ - piece.start >= piece.size) {
            continue;
        }
        uint64_t offset = at_ - piece.start;
        OVERLAPPED where = {};
        where.Offset = static_cast<DWORD>(offset);
        where.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD read = 0;
        DWORD wanted = static_cast<DWORD>(
            std::min<uint64_t>({size, piece.size - offset, 1u << 22}));
        if (!ReadFile(piece.file, data, wanted, &read, &where)) {
            DWORD error = GetLastError();
            return error == ERROR_HANDLE_EOF ? S_OK : HRESULT_FROM_WIN32(error);
        }
        at_ += read;
        if (processed) {
            *processed = read;
        }
        return S_OK;
    }
    return S_OK;  // The end
}

Z7_COM7F_IMF(FileReader::Seek(Int64 offset, UInt32 origin, UInt64* position)) {
    int64_t from = origin == STREAM_SEEK_SET   ? 0
                   : origin == STREAM_SEEK_CUR ? static_cast<int64_t>(at_)
                   : origin == STREAM_SEEK_END ? static_cast<int64_t>(size_)
                                               : -1;
    if (from < 0) {
        return STG_E_INVALIDFUNCTION;
    }
    if (offset < 0 ? from < -offset : from > INT64_MAX - offset) {
        return HRESULT_FROM_WIN32(ERROR_NEGATIVE_SEEK);
    }
    at_ = static_cast<uint64_t>(from + offset);
    if (position) {
        *position = at_;
    }
    return S_OK;
}

Z7_COM7F_IMF(FileReader::GetSize(UInt64* size)) {
    *size = size_;
    return S_OK;
}

// What the archive asks for while it's opened: the password and other pieces.
Z7_CLASS_IMP_COM_3(
  OpenCallback
  , IArchiveOpenCallback
  , IArchiveOpenVolumeCallback
  , ICryptoGetTextPassword
)
   public:
    std::wstring path;
    std::wstring password;
    const Progress* progress = nullptr;
    bool askedPassword = false;
    bool missingPart = false;
    bool cancelled = false;
    uint64_t total = 0;
};

Z7_COM7F_IMF(OpenCallback::SetTotal(const UInt64*, const UInt64* bytes)) {
    if (bytes) {
        total = *bytes;
    }
    return S_OK;
}

Z7_COM7F_IMF(OpenCallback::SetCompleted(const UInt64*, const UInt64* bytes)) {
    if (*progress && !(*progress)(bytes ? *bytes : 0, total)) {
        cancelled = true;
        return E_ABORT;
    }
    return S_OK;
}

Z7_COM7F_IMF(OpenCallback::GetProperty(PROPID id, PROPVARIANT* value)) {
    value->vt = VT_EMPTY;
    if (id == kpidName) {
        value->bstrVal = SysAllocString(NameOf(path).c_str());
        value->vt = VT_BSTR;
    }
    return S_OK;
}

Z7_COM7F_IMF(OpenCallback::GetStream(const wchar_t* name, IInStream** stream)) {
    *stream = nullptr;
    // Only files next to it.
    std::wstring wanted = name ? name : L"";
    if (wanted.empty() || wanted.find_first_of(L"\\/:") != std::wstring::npos) {
        return S_FALSE;
    }
    auto* piece = new FileReader;
    CMyComPtr<IInStream> keep = piece;
    if (piece->Add(FolderOf(path) + L"\\" + wanted, false) != ERROR_SUCCESS) {
        // It's also how the end is found, so this alone doesn't mean much.
        missingPart = true;
        return S_FALSE;
    }
    *stream = keep.Detach();
    return S_OK;
}

Z7_COM7F_IMF(OpenCallback::CryptoGetTextPassword(BSTR* text)) {
    askedPassword = true;
    if (password.empty()) {
        return E_ABORT;
    }
    *text = SysAllocString(password.c_str());
    return *text ? S_OK : E_OUTOFMEMORY;
}

class FileWriter;

// Makes the files.
Z7_CLASS_IMP_COM_2(
  ExtractCallback
  , IArchiveExtractCallback
  , ICryptoGetTextPassword
)
  Z7_IFACE_COM7_IMP(IProgress)
   public:
    std::map<uint32_t, std::wstring> wanted;
    const std::vector<Entry>* entries = nullptr;
    std::map<uint32_t, const Entry*> byIndex;
    std::wstring password;
    std::string zone;
    const Progress* progress = nullptr;

    Extracted result;
    Status stop = Status::Ok;  // Why it was stopped, if it was
    DWORD writeError = 0;

    HRESULT Write(const void* data, UInt32 size, UInt32* processed);
    void Abandon();

   private:
    HRESULT Stop(Status why) {
        stop = why;
        return E_ABORT;
    }
    void MakeFolders(const std::wstring& folder);
    void Finish();

    std::set<std::wstring> folders_;
    std::atomic<uint64_t> total_{0};
    uint32_t index_ = 0;
    bool passwordFits_ = false;
    std::wstring path_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
};

Z7_CLASS_IMP_COM_1(
  FileWriter
  , ISequentialOutStream
)
   public:
    ExtractCallback* owner = nullptr;  // Outlives it
};

Z7_COM7F_IMF(FileWriter::Write(const void* data, UInt32 size, UInt32* processed)) {
    return owner->Write(data, size, processed);
}

HRESULT ExtractCallback::Write(const void* data, UInt32 size, UInt32* processed) {
    DWORD written = 0;
    if (processed) {
        *processed = 0;
    }
    if (file_ == INVALID_HANDLE_VALUE) {
        return E_FAIL;
    }
    if (!WriteFile(file_, data, size, &written, nullptr) || written != size) {
        writeError = GetLastError();
        return Stop(writeError == ERROR_DISK_FULL ||
                            writeError == ERROR_HANDLE_DISK_FULL
                        ? Status::DiskFull
                        : Status::CantWrite);
    }
    if (processed) {
        *processed = written;
    }
    return S_OK;
}

void ExtractCallback::MakeFolders(const std::wstring& folder) {
    if (folder.size() <= 3 || !folders_.insert(folder).second ||
        CreateDirectoryW(Long(folder).c_str(), nullptr) ||
        GetLastError() == ERROR_ALREADY_EXISTS) {
        return;
    }
    MakeFolders(FolderOf(folder));
    CreateDirectoryW(Long(folder).c_str(), nullptr);
}

Z7_COM7F_IMF(ExtractCallback::SetTotal(UInt64 total)) {
    total_ = total;
    return S_OK;
}

Z7_COM7F_IMF(ExtractCallback::SetCompleted(const UInt64* done)) {
    if (*progress && !(*progress)(done ? *done : 0, total_)) {
        return Stop(Status::Cancelled);
    }
    return S_OK;
}

Z7_COM7F_IMF(ExtractCallback::GetStream(UInt32 index,
                                        ISequentialOutStream** stream,
                                        Int32 mode)) {
    *stream = nullptr;
    Abandon();
    index_ = index;
    path_.clear();
    auto found = wanted.find(index);
    if (mode == NArchive::NExtract::NAskMode::kSkip ||
        found == wanted.end()) {
        return S_OK;
    }
    path_ = found->second;
    if (mode != NArchive::NExtract::NAskMode::kExtract) {
        return S_OK;  // It's too damaged to extract, which the result says next
    }
    auto entry = byIndex.find(index);
    if (entry != byIndex.end() && entry->second->folder) {
        MakeFolders(path_);
        path_.clear();
        return S_OK;
    }
    MakeFolders(FolderOf(path_));
    // Never over something that's there.
    file_ = CreateFileW(Long(path_).c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
        writeError = GetLastError();
        if (writeError == ERROR_DISK_FULL) {
            return Stop(Status::DiskFull);
        }
        result.problems.push_back({path_, Status::CantWrite});
        path_.clear();
        return S_OK;  // The others may work
    }
    auto* writer = new FileWriter;
    CMyComPtr<ISequentialOutStream> keep = writer;
    writer->owner = this;
    *stream = keep.Detach();
    return S_OK;
}

Z7_COM7F_IMF(ExtractCallback::PrepareOperation(Int32)) {
    return S_OK;
}

// Closes a file that was written, with its time and marks.
void ExtractCallback::Finish() {
    const Entry* entry = byIndex.count(index_) ? byIndex[index_] : nullptr;
    if (!zone.empty()) {
        HANDLE mark = CreateFileW(
            (Long(path_) + L":Zone.Identifier").c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (mark != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(mark, zone.data(), static_cast<DWORD>(zone.size()),
                      &written, nullptr);
            CloseHandle(mark);
        }
    }
    if (entry && entry->modified) {
        FILETIME time = {static_cast<DWORD>(entry->modified),
                         static_cast<DWORD>(entry->modified >> 32)};
        SetFileTime(file_, nullptr, nullptr, &time);
    }
    CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    DWORD attributes = entry ? entry->attributes & (FILE_ATTRIBUTE_READONLY |
                                                    FILE_ATTRIBUTE_HIDDEN)
                             : 0;
    if (attributes) {
        SetFileAttributesW(Long(path_).c_str(), attributes);
    }
    result.files++;
    // An empty file doesn't say anything about the password.
    passwordFits_ |= entry && entry->encrypted && entry->size > 0;
}

// Removes a file that isn't complete.
void ExtractCallback::Abandon() {
    if (file_ == INVALID_HANDLE_VALUE) {
        return;
    }
    CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    DeleteFileW(Long(path_).c_str());
}

Z7_COM7F_IMF(ExtractCallback::SetOperationResult(Int32 code)) {
    using namespace NArchive::NExtract;
    if (path_.empty()) {
        return S_OK;
    }
    if (code == NOperationResult::kOK) {
        if (file_ != INVALID_HANDLE_VALUE) {
            Finish();
        }
        path_.clear();
        return S_OK;
    }
    Abandon();
    const Entry* entry = byIndex.count(index_) ? byIndex[index_] : nullptr;
    if (code == NOperationResult::kWrongPassword ||
        (entry && entry->encrypted && !passwordFits_ &&
         code != NOperationResult::kUnsupportedMethod)) {
        return Stop(Status::WrongPassword);
    }
    Status why = Status::Damaged;
    if (code == NOperationResult::kUnsupportedMethod) {
        why = Status::Unsupported;
    } else if (code == NOperationResult::kUnavailable ||
               code == NOperationResult::kUnexpectedEnd) {
        why = Status::MissingPart;
    }
    result.problems.push_back({path_, why});
    path_.clear();
    return S_OK;
}

Z7_COM7F_IMF(ExtractCallback::CryptoGetTextPassword(BSTR* text)) {
    if (password.empty()) {
        return Stop(Status::NeedPassword);
    }
    *text = SysAllocString(password.c_str());
    return *text ? S_OK : E_OUTOFMEMORY;
}

class SevenZipReader final : public Reader {
   public:
    ~SevenZipReader() override {
        if (archive_) {
            archive_->Close();
        }
    }

    const std::vector<Entry>& Entries() const override { return entries_; }
    bool Solid() const override { return solid_; }
    const std::wstring& Format() const override { return format_; }

    Extracted Extract(std::vector<Want> wanted, const std::wstring& password,
                      const std::string& zone,
                      const Progress& progress) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto* callback = new ExtractCallback;
        CMyComPtr<IArchiveExtractCallback> keep = callback;
        std::vector<UInt32> indexes;
        for (Want& want : wanted) {
            if (callback->wanted.emplace(want.index, std::move(want.to)).second) {
                indexes.push_back(want.index);
            }
        }
        std::sort(indexes.begin(), indexes.end());
        for (const Entry& entry : entries_) {
            callback->byIndex[entry.index] = &entry;
        }
        callback->password = password;
        callback->zone = zone;
        callback->progress = &progress;
        HRESULT hr = S_OK;
        if (!indexes.empty()) {
            hr = archive_->Extract(indexes.data(),
                                   static_cast<UInt32>(indexes.size()), 0,
                                   callback);
        }
        callback->Abandon();
        Extracted result = std::move(callback->result);
        if (callback->stop != Status::Ok) {
            result.status = callback->stop;
        } else if (FAILED(hr)) {
            result.status = hr == E_NOTIMPL ? Status::Unsupported
                            : hr == HRESULT_FROM_WIN32(ERROR_DISK_FULL)
                                ? Status::DiskFull
                                : Status::Damaged;
        } else if (hr != S_OK && result.files == 0) {
            result.status = Status::Damaged;
        }
        return result;
    }

    Status Open(const std::wstring& path, FileReader* stream,
                const std::wstring& password, const Progress& progress,
                bool onlyTar);

    std::wstring firstName;  // Of the only file in a .gz, as the archive says

   private:
    void ReadEntries(const std::wstring& path);

    // In this order: the archive reads from the stream until it's gone.
    CMyComPtr<IInStream> stream_;
    CMyComPtr<IInArchive> archive_;
    std::mutex mutex_;
    std::vector<Entry> entries_;
    std::wstring format_;
    bool solid_ = false;
};

struct Handler {
    std::wstring name;
    std::vector<std::wstring> extensions;
    GUID id;
};

const std::vector<Handler>& Handlers() {
    static const std::vector<Handler> formats = [] {
        std::vector<Handler> list;
        UINT32 count = 0;
        GetNumberOfFormats(&count);
        for (UINT32 i = 0; i < count; i++) {
            Value name, extensions, id;
            GetHandlerProperty2(i, NArchive::NHandlerPropID::kName, &name);
            GetHandlerProperty2(i, NArchive::NHandlerPropID::kExtension,
                                &extensions);
            GetHandlerProperty2(i, NArchive::NHandlerPropID::kClassID, &id);
            if (id.vt != VT_BSTR ||
                SysStringByteLen(id.bstrVal) != sizeof(GUID)) {
                continue;
            }
                Handler format;
            format.name = name.Text();
            std::wstring text = extensions.Text() + L" ";
            for (size_t from = 0, end;
                 (end = text.find(L' ', from)) != std::wstring::npos;
                 from = end + 1) {
                if (end > from) {
                    format.extensions.push_back(text.substr(from, end - from));
                }
            }
            memcpy(&format.id, id.bstrVal, sizeof(GUID));
            list.push_back(std::move(format));
        }
        return list;
    }();
    return formats;
}

Status SevenZipReader::Open(const std::wstring& path, FileReader* stream,
                            const std::wstring& password,
                            const Progress& progress, bool onlyTar) {
    stream_ = stream;
    std::wstring name = Lower(NameOf(path));
    if (IsFirstPiece(name)) {
        name.resize(name.size() - 4);
    }
    std::wstring extension = name.substr(name.rfind(L'.') + 1);
    // The format the name says first, then any other that takes it.
    std::vector<const Handler*> order;
    for (int pass = 0; pass < 2; pass++) {
        for (const Handler& format : Handlers()) {
            bool fits = std::find(format.extensions.begin(),
                                  format.extensions.end(),
                                  extension) != format.extensions.end();
            if (onlyTar ? pass == 0 && Lower(format.name) == L"tar"
                        : fits == (pass == 0)) {
                order.push_back(&format);
            }
        }
    }
    bool asked = false;
    bool missing = false;
    for (const Handler* format : order) {
        CMyComPtr<IInArchive> archive;
        if (CreateArchiver(&format->id, &IID_IInArchive,
                           reinterpret_cast<void**>(&archive)) != S_OK) {
            continue;
        }
        auto* callback = new OpenCallback;
        CMyComPtr<IArchiveOpenCallback> keep = callback;
        callback->path = path;
        callback->password = password;
        callback->progress = &progress;
        stream_->Seek(0, STREAM_SEEK_SET, nullptr);
        const UInt64 start = 0;
        HRESULT hr = archive->Open(stream_, &start, callback);
        if (callback->cancelled) {
            return Status::Cancelled;
        }
        asked |= callback->askedPassword;
        if (hr == S_OK) {
            archive_ = archive;
            format_ = format->name;
            ReadEntries(path);
            return Status::Ok;
        }
        archive->Close();
        if (callback->askedPassword) {
            return password.empty() ? Status::NeedPassword
                                    : Status::WrongPassword;
        }
        missing |= callback->missingPart;
    }
    return missing ? Status::MissingPart : Status::NotArchive;
}

void SevenZipReader::ReadEntries(const std::wstring& path) {
    Value solid;
    archive_->GetArchiveProperty(kpidSolid, &solid);
    solid_ = solid.Yes();
    UInt32 count = 0;
    archive_->GetNumberOfItems(&count);
    entries_.reserve(count);
    for (UInt32 i = 0; i < count; i++) {
        auto is = [&](PROPID id) {
            Value value;
            return archive_->GetProperty(i, id, &value) == S_OK && value.Yes();
        };
        auto text = [&](PROPID id) {
            Value value;
            return archive_->GetProperty(i, id, &value) == S_OK ? value.Text()
                                                                : L"";
        };
        if (is(kpidIsAltStream) || is(kpidIsDeleted) || is(kpidIsAnti)) {
            continue;
        }
        Entry entry;
        entry.index = i;
        std::wstring raw = text(kpidPath);
        if (count == 1) {
            firstName = raw;
        }
        if (raw.empty() && count == 1) {
            raw = ArchiveStem(NameOf(path));  // "notes.txt.gz" -> "notes.txt"
        }
        entry.path = SafePath(raw);
        if (entry.path.empty()) {
            continue;
        }
        entry.folder = is(kpidIsDir);
        entry.encrypted = is(kpidEncrypted);
        Value size;
        if (archive_->GetProperty(i, kpidSize, &size) == S_OK) {
            entry.sizeKnown = size.Number(entry.size);
        }
        Value crc;
        if (archive_->GetProperty(i, kpidCRC, &crc) == S_OK && crc.vt == VT_UI4) {
            entry.crcKnown = true;
            entry.crc = crc.ulVal;
        }
        Value time;
        if (archive_->GetProperty(i, kpidMTime, &time) == S_OK &&
            time.vt == VT_FILETIME) {
            entry.modified =
                static_cast<uint64_t>(time.filetime.dwHighDateTime) << 32 |
                time.filetime.dwLowDateTime;
        }
        Value attributes;
        uint64_t bits = 0;
        if (archive_->GetProperty(i, kpidAttrib, &attributes) == S_OK &&
            attributes.Number(bits)) {
            entry.attributes = static_cast<uint32_t>(bits);
        }
        // Links can lead anywhere on the disk.
        Value posix;
        uint64_t mode = 0;
        bool posixLink =
            archive_->GetProperty(i, kpidPosixAttrib, &posix) == S_OK &&
            posix.Number(mode) && (mode & 0170000) == 0120000;
        // ZIP and 7z keep it in the upper half, if this bit is set.
        bool attributeLink = (entry.attributes & 0x8000) &&
                             (entry.attributes >> 16 & 0170000) == 0120000;
        entry.link = posixLink || attributeLink ||
                     (entry.attributes & FILE_ATTRIBUTE_REPARSE_POINT &&
                      !(entry.attributes & 0x8000)) ||
                     !text(kpidSymLink).empty() || !text(kpidHardLink).empty();
        entries_.push_back(std::move(entry));
    }
}

}  // namespace

Status Open(const std::wstring& path, const std::wstring& password,
            const std::wstring& scratch, const Progress& progress,
            std::unique_ptr<Reader>& reader) try {
    auto open = [&](const std::wstring& from, bool onlyTar, bool deleteAfter,
                    std::unique_ptr<SevenZipReader>& opened) {
        auto* stream = new FileReader;
        CMyComPtr<IInStream> keep = stream;
        if (DWORD error = stream->Add(from, deleteAfter)) {
            return StatusOf(error);
        }
        if (IsFirstPiece(from)) {
            for (int number = 2; number < 1000; number++) {
                std::wstring digits = std::to_wstring(number);
                if (stream->Add(from.substr(0, from.size() - 3) +
                                    std::wstring(3 - digits.size(), L'0') +
                                    digits,
                                false) != ERROR_SUCCESS) {
                    break;
                }
            }
        }
        opened = std::make_unique<SevenZipReader>();
        return opened->Open(from, stream, password, progress, onlyTar);
    };

    std::unique_ptr<SevenZipReader> outer;
    Status status = open(path, false, false, outer);
    if (status != Status::Ok) {
        return status;
    }
    bool packed = outer->Format() == L"gzip" || outer->Format() == L"bzip2" ||
                  outer->Format() == L"xz" || outer->Format() == L"zstd";
    if (packed && outer->Entries().size() == 1 && !scratch.empty() &&
        (IsPackedTar(NameOf(path)) ||
         EndsWith(Lower(outer->firstName), L".tar"))) {
        std::wstring tar = scratch + L"\\" +
                           std::to_wstring(GetTickCount64()) + L"-" +
                           std::to_wstring(GetCurrentThreadId()) + L".tar";
        Extracted unpacked = outer->Extract({{outer->Entries()[0].index, tar}},
                                            password, "", progress);
        if (unpacked.status != Status::Ok) {
            return unpacked.status;
        }
        std::unique_ptr<SevenZipReader> inner;
        if (unpacked.files == 1) {
            status = open(tar, true, true, inner);
            if (status == Status::Ok) {
                reader = std::move(inner);
                return status;
            }
            inner.reset();
            DeleteFileW(tar.c_str());
            if (status == Status::Cancelled) {
                return status;
            }
        } else if (!unpacked.problems.empty()) {
            return unpacked.problems[0].why;
        }
    }
    reader = std::move(outer);
    return Status::Ok;
} catch (const std::bad_alloc&) {
    return Status::Failed;
}

namespace {

// A file or folder that goes into an archive.
struct NewItem {
    std::wstring from;
    std::wstring name;  // With the folders it's in, in the archive
    bool folder = false;
    uint64_t size = 0;
    FILETIME modified = {};
    DWORD attributes = 0;
};

// Links to other places. Files that are only in the cloud so far also have a
// reparse point, but those are read like any other.
bool IsLink(const WIN32_FIND_DATAW& found) {
    return (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           (found.dwReserved0 == IO_REPARSE_TAG_SYMLINK ||
            found.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
}

struct Listing {
    std::vector<NewItem> items;
    Created* created = nullptr;
    const Progress* progress = nullptr;
    bool cancelled = false;

    void Add(const WIN32_FIND_DATAW& found, const std::wstring& path,
             const std::wstring& name) {
        if (*progress && items.size() % 64 == 0 && !(*progress)(0, 0)) {
            cancelled = true;
        }
        if (cancelled) {
            return;
        }
        if (IsLink(found)) {
            created->links++;
            return;
        }
        NewItem item;
        item.from = path;
        item.name = name;
        item.folder = found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        item.size = item.folder ? 0
                                : static_cast<uint64_t>(found.nFileSizeHigh) << 32 |
                                      found.nFileSizeLow;
        item.modified = found.ftLastWriteTime;
        item.attributes = found.dwFileAttributes &
                          (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN |
                           FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_DIRECTORY |
                           FILE_ATTRIBUTE_ARCHIVE);
        bool folder = item.folder;
        items.push_back(std::move(item));
        if (!folder) {
            created->files++;
            return;
        }
        created->folders++;
        WIN32_FIND_DATAW inside = {};
        HANDLE find = FindFirstFileW((Long(path) + L"\\*").c_str(), &inside);
        if (find == INVALID_HANDLE_VALUE) {
            created->problems.push_back({path, StatusOf(GetLastError())});
            return;
        }
        do {
            if (wcscmp(inside.cFileName, L".") != 0 &&
                wcscmp(inside.cFileName, L"..") != 0) {
                Add(inside, path + L"\\" + inside.cFileName,
                    name + L"\\" + inside.cFileName);
            }
        } while (!cancelled && FindNextFileW(find, &inside));
        FindClose(find);
    }
};

// Writes the archive. 7-Zip goes back to fill in sizes it knows later.
Z7_CLASS_IMP_COM_1(
  ArchiveWriter
  , IOutStream
)
  Z7_IFACE_COM7_IMP(ISequentialOutStream)
   public:
    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD error = 0;
    ~ArchiveWriter() { Close(); }
    bool Close() {
        bool ok = file == INVALID_HANDLE_VALUE || CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        return ok;
    }
};

Z7_COM7F_IMF(ArchiveWriter::Write(const void* data, UInt32 size,
                                  UInt32* processed)) {
    DWORD written = 0;
    BOOL ok = WriteFile(file, data, size, &written, nullptr);
    if (processed) {
        *processed = written;
    }
    if (!ok || (written == 0 && size > 0)) {
        error = ok ? ERROR_DISK_FULL : GetLastError();
        return HRESULT_FROM_WIN32(error);
    }
    return S_OK;
}

Z7_COM7F_IMF(ArchiveWriter::Seek(Int64 offset, UInt32 origin, UInt64* position)) {
    LARGE_INTEGER to, now = {};
    to.QuadPart = offset;
    if (origin > STREAM_SEEK_END) {
        return STG_E_INVALIDFUNCTION;
    }
    if (!SetFilePointerEx(file, to, &now, origin)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (position) {
        *position = static_cast<UInt64>(now.QuadPart);
    }
    return S_OK;
}

Z7_COM7F_IMF(ArchiveWriter::SetSize(UInt64 size)) {
    LARGE_INTEGER zero = {}, now = {}, to;
    to.QuadPart = static_cast<LONGLONG>(size);
    bool ok = SetFilePointerEx(file, zero, &now, FILE_CURRENT) &&
              SetFilePointerEx(file, to, nullptr, FILE_BEGIN) &&
              SetEndOfFile(file);
    if (!ok) {
        error = GetLastError();
    }
    return SetFilePointerEx(file, now, nullptr, FILE_BEGIN) && ok
               ? S_OK
               : HRESULT_FROM_WIN32(error ? error : GetLastError());
}

// Tells 7-Zip what to put in. It can ask from several threads.
Z7_CLASS_IMP_COM_2(
  CreateCallback
  , IArchiveUpdateCallback
  , ICryptoGetTextPassword2
)
  Z7_IFACE_COM7_IMP(IProgress)
   public:
    const std::vector<NewItem>* items = nullptr;
    std::wstring password;
    const Progress* progress = nullptr;
    std::atomic<uint64_t> total{0};
    std::atomic<bool> cancelled{false};

    std::mutex mutex;
    Created* created = nullptr;
};

Z7_COM7F_IMF(CreateCallback::SetTotal(UInt64 size)) {
    total = size;
    return S_OK;
}

Z7_COM7F_IMF(CreateCallback::SetCompleted(const UInt64* done)) {
    if (*progress && !(*progress)(done ? *done : 0, total)) {
        cancelled = true;
        return E_ABORT;
    }
    return S_OK;
}

Z7_COM7F_IMF(CreateCallback::GetUpdateItemInfo(UInt32, Int32* newData,
                                               Int32* newProps,
                                               UInt32* indexInArchive)) {
    if (newData) {
        *newData = 1;
    }
    if (newProps) {
        *newProps = 1;
    }
    if (indexInArchive) {
        *indexInArchive = static_cast<UInt32>(-1);
    }
    return S_OK;
}

Z7_COM7F_IMF(CreateCallback::GetProperty(UInt32 index, PROPID id,
                                         PROPVARIANT* value)) {
    value->vt = VT_EMPTY;
    const NewItem& item = (*items)[index];
    switch (id) {
        case kpidIsAnti:
            value->vt = VT_BOOL;
            value->boolVal = VARIANT_FALSE;
            break;
        case kpidIsDir:
            value->vt = VT_BOOL;
            value->boolVal = item.folder ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case kpidPath:
            value->bstrVal = SysAllocString(item.name.c_str());
            if (!value->bstrVal) {
                return E_OUTOFMEMORY;
            }
            value->vt = VT_BSTR;
            break;
        case kpidSize:
            value->vt = VT_UI8;
            value->uhVal.QuadPart = item.size;
            break;
        case kpidAttrib:
            value->vt = VT_UI4;
            value->ulVal = item.attributes;
            break;
        case kpidMTime:
            value->vt = VT_FILETIME;
            value->filetime = item.modified;
            break;
    }
    return S_OK;
}

Z7_COM7F_IMF(CreateCallback::GetStream(UInt32 index,
                                       ISequentialInStream** stream)) {
    *stream = nullptr;
    const NewItem& item = (*items)[index];
    if (item.folder) {
        return S_OK;
    }
    auto* reader = new FileReader;
    CMyComPtr<ISequentialInStream> keep = reader;
    DWORD error = reader->Add(item.from, false);
    std::lock_guard<std::mutex> lock(mutex);
    if (error) {
        created->files--;
        created->problems.push_back({item.from, StatusOf(error)});
        return S_FALSE;  // Goes on without it
    }
    *stream = keep.Detach();
    return S_OK;
}

Z7_COM7F_IMF(CreateCallback::SetOperationResult(Int32)) {
    return S_OK;
}

Z7_COM7F_IMF(CreateCallback::CryptoGetTextPassword2(Int32* defined,
                                                    BSTR* text)) {
    *defined = !password.empty();
    *text = SysAllocString(password.c_str());
    return *text ? S_OK : E_OUTOFMEMORY;
}

HRESULT SetOptions(IOutArchive* archive, Kind kind, bool password) {
    CMyComPtr<ISetProperties> set;
    archive->QueryInterface(IID_ISetProperties, reinterpret_cast<void**>(&set));
    if (!set) {
        return E_NOTIMPL;
    }
    std::vector<const wchar_t*> names = {L"x"};
    Value values[3];
    values[0].vt = VT_UI4;
    values[0].ulVal = 5;
    if (kind == Kind::Zip) {
        names.push_back(L"cu");  // Names as UTF-8, whatever is in them
        values[1].vt = VT_BOOL;
        values[1].boolVal = VARIANT_TRUE;
        if (password) {
            names.push_back(L"em");
            values[2].bstrVal = SysAllocString(L"AES256");
            values[2].vt = VT_BSTR;
        }
    } else if (password) {
        names.push_back(L"he");
        values[1].vt = VT_BOOL;
        values[1].boolVal = VARIANT_TRUE;
    }
    PROPVARIANT plain[3];
    memcpy(plain, values, sizeof(plain));
    return set->SetProperties(names.data(), plain,
                              static_cast<UInt32>(names.size()));
}

}  // namespace

Created Create(const std::vector<std::wstring>& paths, const std::wstring& to,
               Kind kind, const std::wstring& password,
               const Progress& progress) try {
    Created created;
    auto fail = [&created](Status why) {
        created.status = why;
        return created;
    };
    Listing listing;
    listing.created = &created;
    listing.progress = &progress;
    std::vector<std::wstring> names;
    for (const std::wstring& path : paths) {
        names.push_back(NameOf(path));
    }
    names = DifferentNames(names);
    for (size_t i = 0; i < paths.size() && !listing.cancelled; i++) {
        WIN32_FIND_DATAW found = {};
        HANDLE find = names[i].empty()
                          ? INVALID_HANDLE_VALUE
                          : FindFirstFileW(Long(paths[i]).c_str(), &found);
        if (find == INVALID_HANDLE_VALUE) {
            created.problems.push_back({paths[i], StatusOf(GetLastError())});
            continue;
        }
        FindClose(find);
        listing.Add(found, paths[i], names[i]);
    }
    if (listing.cancelled) {
        return fail(Status::Cancelled);
    }
    if (listing.items.empty()) {
        return fail(created.problems.empty() ? Status::NotFound
                                             : created.problems[0].why);
    }

    CMyComPtr<IOutArchive> archive;
    for (const Handler& handler : Handlers()) {
        if (Lower(handler.name) == (kind == Kind::Zip ? L"zip" : L"7z") &&
            CreateArchiver(&handler.id, &IID_IOutArchive,
                           reinterpret_cast<void**>(&archive)) == S_OK) {
            break;
        }
    }
    if (!archive || FAILED(SetOptions(archive, kind, !password.empty()))) {
        return fail(Status::Failed);
    }

    auto* writer = new ArchiveWriter;
    CMyComPtr<IOutStream> keepWriter = writer;
    writer->file = CreateFileW(Long(to).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                               nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    if (writer->file == INVALID_HANDLE_VALUE) {
        return fail(GetLastError() == ERROR_DISK_FULL ? Status::DiskFull
                                                      : Status::CantWrite);
    }
    auto* callback = new CreateCallback;
    CMyComPtr<IArchiveUpdateCallback> keepCallback = callback;
    callback->items = &listing.items;
    callback->password = password;
    callback->progress = &progress;
    callback->created = &created;
    HRESULT hr = archive->UpdateItems(
        writer, static_cast<UInt32>(listing.items.size()), callback);
    if (!writer->Close() && hr == S_OK) {
        hr = E_FAIL;
        writer->error = GetLastError();
    }
    bool full = writer->error == ERROR_DISK_FULL ||
                writer->error == ERROR_HANDLE_DISK_FULL;
    Status status = callback->cancelled             ? Status::Cancelled
                    : full                          ? Status::DiskFull
                    : writer->error                 ? Status::CantWrite
                    : hr != S_OK                    ? Status::Failed
                    : created.files + created.folders == 0 &&
                            !created.problems.empty()
                        ? created.problems[0].why
                        : Status::Ok;
    if (status != Status::Ok) {
        DeleteFileW(Long(to).c_str());
    }
    created.status = status;
    return created;
} catch (const std::bad_alloc&) {
    DeleteFileW(Long(to).c_str());
    Created created;
    created.status = Status::Failed;
    return created;
}

}  // namespace archive
