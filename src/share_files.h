// Opens Windows' own Share window for files (Windows.ApplicationModel
// .DataTransfer). Windows' Share command for the right-click menu does nothing
// outside File Explorer on some PCs, and doesn't tell.
//
// MinGW has no headers for it, so the few interfaces it takes are written out
// here, as in picture_text.h.

#pragma once

#include <windows.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "picture_text.h"

namespace sharefiles {

using picturetext::GetFactory;
using picturetext::Ref;

namespace abi {

struct IStorageFileStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetFileFromPathAsync(HSTRING path,
                                                           IInspectable** result) = 0;
};

struct IAsyncFile : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IInspectable** file) = 0;
};

struct IIterator : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Current(IInspectable** item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean* has) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean* has) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 room, IInspectable** items,
                                              UINT32* count) = 0;
};

struct IIterable : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE First(IIterator** result) = 0;
};

struct IPackageProperties : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Title(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Title(HSTRING value) = 0;
    // And more that isn't needed
};

struct IDataPackage : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetView(IUnknown** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Properties(IPackageProperties** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RequestedOperation(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_RequestedOperation(UINT32 value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_OperationCompleted(IUnknown* handler,
                                                             INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_OperationCompleted(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Destroyed(IUnknown* handler,
                                                    INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Destroyed(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetData(HSTRING format, IUnknown* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDataProvider(HSTRING format,
                                                      IUnknown* provider) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetText(HSTRING value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetUri(IUnknown* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetHtmlFormat(HSTRING value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ResourceMap(IUnknown** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetRtf(HSTRING value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBitmap(IUnknown* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetStorageItemsReadOnly(IIterable* items) = 0;
};

struct IDataRequest : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Data(IDataPackage** result) = 0;
};

struct IDataRequestedEventArgs : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Request(IDataRequest** result) = 0;
};

struct IDataTransferManager : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE add_DataRequested(IUnknown* handler,
                                                        INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DataRequested(INT64 token) = 0;
};

struct IDataTransferManagerInterop : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetForWindow(HWND window, REFIID iid,
                                                   void** manager) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShowShareUIForWindow(HWND window) = 0;
};

struct IDataRequestedHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable* sender,
                                             IDataRequestedEventArgs* args) = 0;
};

inline constexpr IID kStorageFileStatics = {
    0x5984c710, 0xdaf2, 0x43c8, {0x8b, 0xb4, 0xa4, 0xd3, 0xea, 0xcf, 0xd0, 0x3f}};
inline constexpr IID kStorageItem = {
    0x4207a996, 0xca2f, 0x42f7, {0xbd, 0xe8, 0x8b, 0x10, 0x45, 0x7a, 0x7f, 0x30}};
inline constexpr IID kIterable = {
    0xbb8b8418, 0x65d1, 0x544b, {0xb0, 0x83, 0x6d, 0x17, 0x2f, 0x56, 0x8c, 0x73}};
inline constexpr IID kIterator = {
    0x05b487c2, 0x3830, 0x5d3c, {0x98, 0xda, 0x25, 0xfa, 0x11, 0x54, 0x2d, 0xbd}};
inline constexpr IID kHandler = {
    0xec6f9cc8, 0x46d0, 0x5e0e, {0xb4, 0xd2, 0x7d, 0x77, 0x73, 0xae, 0x37, 0xa0}};
inline constexpr IID kInterop = {
    0x3a3dcd6c, 0x3eab, 0x43dc, {0xbc, 0xde, 0x45, 0x67, 0x1c, 0xe8, 0x00, 0xc8}};
inline constexpr IID kManager = {
    0xa5caee9b, 0x8708, 0x49d1, {0x8d, 0x36, 0x67, 0xd2, 0x5a, 0x8d, 0xa0, 0x0c}};
inline constexpr IID kInspectable = {
    0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};
inline constexpr IID kAgile = {
    0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

}  // namespace abi

// Counts its references, and answers for one interface.
template <typename Interface, const IID& kIid>
class Object : public Interface {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, kIid) ||
            IsEqualIID(iid, abi::kAgile) ||
            (std::is_base_of_v<IInspectable, Interface> &&
             IsEqualIID(iid, abi::kInspectable))) {
            *result = static_cast<Interface*>(this);
            this->AddRef();
            return S_OK;
        }
        *result = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --references_;
        if (!left) {
            delete this;
        }
        return left;
    }
    virtual ~Object() = default;

private:
    std::atomic<ULONG> references_ = 1;
};

template <typename Interface, const IID& kIid>
class Inspectable : public Object<Interface, kIid> {
public:
    HRESULT STDMETHODCALLTYPE GetIids(ULONG* count, IID** ids) override {
        *count = 0;
        *ids = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* name) override {
        *name = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel* level) override {
        *level = BaseTrust;
        return S_OK;
    }
};

// The files as Windows wants them. Holds a reference to each.
class Files {
public:
    Files() = default;
    Files(const Files& other) : items_(other.items_) {
        for (IInspectable* item : items_) {
            item->AddRef();
        }
    }
    Files& operator=(Files other) {
        std::swap(items_, other.items_);
        return *this;
    }
    ~Files() {
        for (IInspectable* item : items_) {
            item->Release();
        }
    }
    void Take(IInspectable* item) { items_.push_back(item); }
    size_t size() const { return items_.size(); }
    IInspectable* operator[](size_t i) const { return items_[i]; }

private:
    std::vector<IInspectable*> items_;
};

class FileIterator : public Inspectable<abi::IIterator, abi::kIterator> {
public:
    explicit FileIterator(const Files& files) : files_(files) {}
    HRESULT STDMETHODCALLTYPE get_Current(IInspectable** item) override {
        *item = nullptr;
        if (at_ >= files_.size()) {
            return static_cast<HRESULT>(0x8000000B);  // E_BOUNDS
        }
        *item = files_[at_];
        (*item)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean* has) override {
        *has = at_ < files_.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE MoveNext(boolean* has) override {
        if (at_ < files_.size()) {
            at_++;
        }
        return get_HasCurrent(has);
    }
    HRESULT STDMETHODCALLTYPE GetMany(UINT32 room, IInspectable** items,
                                      UINT32* count) override {
        *count = 0;
        while (*count < room && at_ < files_.size()) {
            items[*count] = files_[at_++];
            items[(*count)++]->AddRef();
        }
        return S_OK;
    }

private:
    Files files_;
    size_t at_ = 0;
};

class FileList : public Inspectable<abi::IIterable, abi::kIterable> {
public:
    explicit FileList(const Files& files) : files_(files) {}
    HRESULT STDMETHODCALLTYPE First(abi::IIterator** result) override {
        *result = new FileIterator(files_);
        return S_OK;
    }

private:
    Files files_;
};

// Windows asks for the files when it opens its window.
class Handler : public Object<abi::IDataRequestedHandler, abi::kHandler> {
public:
    Handler(const Files& files, std::wstring title)
        : files_(files), title_(std::move(title)) {}
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*,
                                     abi::IDataRequestedEventArgs* args) override {
        Ref<abi::IDataRequest> request;
        Ref<abi::IDataPackage> data;
        Ref<abi::IPackageProperties> properties;
        HRESULT hr;
        if (FAILED(hr = args->get_Request(request.Put())) ||
            FAILED(hr = request->get_Data(data.Put())) ||
            FAILED(hr = data->get_Properties(properties.Put()))) {
            return hr;
        }
        HSTRING title = nullptr;  // It must have one
        if (SUCCEEDED(hr = WindowsCreateString(
                          title_.c_str(), static_cast<UINT32>(title_.size()),
                          &title))) {
            hr = properties->put_Title(title);
            WindowsDeleteString(title);
        }
        if (FAILED(hr)) {
            return hr;
        }
        data->put_RequestedOperation(1 /*Copy*/);
        Ref<FileList> list;
        *list.Put() = new FileList(files_);
        return data->SetStorageItemsReadOnly(list.Get());
    }

private:
    Files files_;
    std::wstring title_;
};

// Looks up the files. This can take a while on a network, so call it on a
// background thread where COM is initialized.
inline HRESULT Find(const std::vector<std::wstring>& paths, Files& files) {
    Ref<abi::IStorageFileStatics> statics;
    HRESULT hr =
        GetFactory(L"Windows.Storage.StorageFile", abi::kStorageFileStatics, statics);
    if (FAILED(hr)) {
        return hr;
    }
    ULONGLONG until = GetTickCount64() + 15000;
    for (const std::wstring& path : paths) {
        HSTRING text = nullptr;
        Ref<IInspectable> started;
        if (FAILED(hr = WindowsCreateString(path.c_str(),
                                            static_cast<UINT32>(path.size()),
                                            &text))) {
            return hr;
        }
        hr = statics->GetFileFromPathAsync(text, started.Put());
        WindowsDeleteString(text);
        Ref<picturetext::abi::IAsyncState> state;
        if (FAILED(hr) || FAILED(hr = started->QueryInterface(
                                     picturetext::abi::kAsyncInfo, state.PutVoid()))) {
            return hr;
        }
        INT32 status = 0;
        while (SUCCEEDED(hr = state->get_Status(&status)) && status == 0) {
            if (GetTickCount64() > until) {
                state->Cancel();
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
            Sleep(5);
        }
        if (FAILED(hr)) {
            return hr;
        }
        if (status != 1) {
            HRESULT error = E_FAIL;
            state->get_ErrorCode(&error);
            return FAILED(error) ? error : E_FAIL;
        }
        // An async operation's own interface is the one it was returned as.
        Ref<IInspectable> file;
        IInspectable* item = nullptr;
        if (FAILED(hr = static_cast<abi::IAsyncFile*>(started.Get())
                            ->GetResults(file.Put())) ||
            FAILED(hr = file->QueryInterface(abi::kStorageItem,
                                             reinterpret_cast<void**>(&item)))) {
            return hr;
        }
        files.Take(item);
    }
    return S_OK;
}

// Opens the window, over `window`. Call it on the thread of that window.
inline HRESULT Show(HWND window, const Files& files, const std::wstring& title) {
    static abi::IDataTransferManagerInterop* interop = nullptr;
    static abi::IDataTransferManager* manager = nullptr;
    static INT64 token = 0;
    static bool waiting = false;
    HRESULT hr;
    if (!manager) {
        Ref<abi::IDataTransferManagerInterop> factory;
        if (FAILED(hr = GetFactory(
                       L"Windows.ApplicationModel.DataTransfer.DataTransferManager",
                       abi::kInterop, factory)) ||
            FAILED(hr = factory->GetForWindow(window, abi::kManager,
                                              reinterpret_cast<void**>(&manager)))) {
            return hr;
        }
        interop = factory.Get();
        interop->AddRef();
    }
    if (waiting) {
        manager->remove_DataRequested(token);
        waiting = false;
    }
    Ref<Handler> handler;
    *handler.Put() = new Handler(files, title);
    if (FAILED(hr = manager->add_DataRequested(handler.Get(), &token))) {
        return hr;
    }
    waiting = true;
    return interop->ShowShareUIForWindow(window);
}

}  // namespace sharefiles
