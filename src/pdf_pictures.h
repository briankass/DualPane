// Draws the pages of PDFs with the PDF reader that's part of Windows
// (Windows.Data.Pdf). Everything happens on this PC.
//
// MinGW has no headers for it, so the few interfaces it takes are written out
// here. Call these on a background thread where COM is initialized for
// multithreading.

#pragma once

#include <windows.h>
#include <shlwapi.h>
#include <shcore.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>

#include "picture_text.h"

namespace pdfpictures {

using picturetext::GetFactory;
using picturetext::Ref;
using picturetext::abi::IAsyncState;
using picturetext::abi::kAsyncInfo;

namespace abi {

struct Size {
    float width, height;
};

struct Rect {
    float x, y, width, height;
};

struct IAsyncDone : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults() = 0;
};

struct IPdfPageRenderOptions : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_SourceRect(Rect* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_SourceRect(Rect value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DestinationWidth(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DestinationWidth(UINT32 value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DestinationHeight(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DestinationHeight(UINT32 value) = 0;
};

struct IPdfPage : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RenderToStreamAsync(IUnknown* stream,
                                                          IAsyncDone** done) = 0;
    virtual HRESULT STDMETHODCALLTYPE
    RenderWithOptionsToStreamAsync(IUnknown* stream, IPdfPageRenderOptions* options,
                                   IAsyncDone** done) = 0;
    virtual HRESULT STDMETHODCALLTYPE PreparePageAsync(IAsyncDone** done) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Index(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(Size* value) = 0;
};

struct IPdfDocument : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetPage(UINT32 index, IPdfPage** page) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PageCount(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPasswordProtected(boolean* value) = 0;
};

struct IAsyncDocument : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IPdfDocument** result) = 0;
};

struct IPdfDocumentStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileAsync(IUnknown* file,
                                                        IAsyncDocument** done) = 0;
    virtual HRESULT STDMETHODCALLTYPE
    LoadFromFileWithPasswordAsync(IUnknown* file, HSTRING password,
                                  IAsyncDocument** done) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromStreamAsync(IUnknown* stream,
                                                          IAsyncDocument** done) = 0;
    virtual HRESULT STDMETHODCALLTYPE
    LoadFromStreamWithPasswordAsync(IUnknown* stream, HSTRING password,
                                    IAsyncDocument** done) = 0;
};

constexpr IID kPdfDocumentStatics = {
    0x433a0b5f, 0xc007, 0x4788, {0x90, 0xf2, 0x08, 0x14, 0x3d, 0x92, 0x25, 0x99}};
constexpr IID kPdfPageRenderOptions = {
    0x3c98056f, 0xb7cf, 0x4c29, {0x9a, 0x04, 0x52, 0xd9, 0x02, 0x67, 0xf4, 0x25}};
constexpr IID kRandomAccessStream = {
    0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};

}  // namespace abi

using Cancelled = std::function<bool()>;

inline HRESULT Wait(IInspectable* work, const Cancelled& cancelled) {
    Ref<IAsyncState> state;
    HRESULT hr = work->QueryInterface(kAsyncInfo, state.PutVoid());
    if (FAILED(hr)) {
        return hr;
    }
    for (int i = 0;; i++) {
        INT32 status = 0;
        if (FAILED(hr = state->get_Status(&status))) {
            return hr;
        }
        if (status == 1) {
            return S_OK;
        }
        if (status != 0) {
            HRESULT error = E_FAIL;
            state->get_ErrorCode(&error);
            return FAILED(error) ? error : E_FAIL;
        }
        if (cancelled()) {
            state->Cancel();
            return E_ABORT;
        }
        Sleep(i < 20 ? 1 : 5);
    }
}

// An open PDF. The file is in use for as long as this is there.
class Document {
   public:
    HRESULT Load(const std::wstring& path, const std::wstring& password,
                 const Cancelled& cancelled) {
        Ref<IStream> file;
        HRESULT hr = SHCreateStreamOnFileEx(path.c_str(),
                                            STGM_READ | STGM_SHARE_DENY_NONE, 0,
                                            FALSE, nullptr, file.Put());
        return FAILED(hr) ? hr : Load(file.Get(), password, cancelled);
    }

    // One that's in memory, without a password.
    HRESULT Load(const std::string& bytes, const Cancelled& cancelled) {
        Ref<IStream> memory;
        *memory.Put() =
            SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()),
                              static_cast<UINT>(bytes.size()));
        return memory ? Load(memory.Get(), L"", cancelled) : E_OUTOFMEMORY;
    }

    HRESULT Load(IStream* file, const std::wstring& password,
                 const Cancelled& cancelled) {
        HRESULT hr = S_OK;
        Ref<IUnknown> stream;
        Ref<abi::IPdfDocumentStatics> readers;
        Ref<abi::IAsyncDocument> loading;
        if (FAILED(hr = CreateRandomAccessStreamOverStream(
                       file, BSOS_DEFAULT, abi::kRandomAccessStream,
                       stream.PutVoid())) ||
            FAILED(hr = GetFactory(L"Windows.Data.Pdf.PdfDocument",
                                   abi::kPdfDocumentStatics, readers))) {
            return hr;
        }
        if (password.empty()) {
            hr = readers->LoadFromStreamAsync(stream.Get(), loading.Put());
        } else {
            HSTRING text = nullptr;
            hr = WindowsCreateString(password.c_str(),
                                     static_cast<UINT32>(password.size()), &text);
            if (SUCCEEDED(hr)) {
                hr = readers->LoadFromStreamWithPasswordAsync(stream.Get(), text,
                                                              loading.Put());
                WindowsDeleteString(text);
            }
        }
        if (FAILED(hr) || FAILED(hr = Wait(loading.Get(), cancelled))) {
            return hr;
        }
        return loading->GetResults(document_.Put());
    }

    // A picture whose longest side is this long, or null.
    HBITMAP Draw(IWICImagingFactory* factory, int number, int side,
                 const Cancelled& cancelled) {
        if (!document_) {
            return nullptr;
        }
        Ref<abi::IPdfPage> page;
        abi::Size size = {};
        if (FAILED(document_->GetPage(static_cast<UINT32>(number), page.Put())) ||
            FAILED(page->get_Size(&size)) || !(size.width > 0) ||
            !(size.height > 0)) {
            return nullptr;
        }
        double scale = side / static_cast<double>(std::max(size.width, size.height));
        UINT32 width = std::max(1, static_cast<int>(size.width * scale + 0.5));
        UINT32 height = std::max(1, static_cast<int>(size.height * scale + 0.5));

        HSTRING name = nullptr;
        constexpr WCHAR kOptions[] = L"Windows.Data.Pdf.PdfPageRenderOptions";
        Ref<IInspectable> made;
        Ref<abi::IPdfPageRenderOptions> options;
        HRESULT hr = WindowsCreateString(kOptions, ARRAYSIZE(kOptions) - 1, &name);
        if (SUCCEEDED(hr)) {
            hr = RoActivateInstance(name, made.Put());
            WindowsDeleteString(name);
        }
        Ref<IStream> memory;
        *memory.Put() = SHCreateMemStream(nullptr, 0);
        Ref<IUnknown> stream;
        Ref<abi::IAsyncDone> drawing;
        if (FAILED(hr) ||
            FAILED(made->QueryInterface(abi::kPdfPageRenderOptions,
                                        options.PutVoid())) ||
            FAILED(options->put_DestinationWidth(width)) ||
            FAILED(options->put_DestinationHeight(height)) || !memory ||
            FAILED(CreateRandomAccessStreamOverStream(
                memory.Get(), BSOS_DEFAULT, abi::kRandomAccessStream,
                stream.PutVoid())) ||
            FAILED(page->RenderWithOptionsToStreamAsync(stream.Get(), options.Get(),
                                                        drawing.Put())) ||
            FAILED(Wait(drawing.Get(), cancelled)) ||
            FAILED(drawing->GetResults())) {
            return nullptr;
        }

        LARGE_INTEGER start = {};
        Ref<IWICBitmapDecoder> decoder;
        Ref<IWICBitmapFrameDecode> frame;
        Ref<IWICFormatConverter> converter;
        if (FAILED(memory->Seek(start, STREAM_SEEK_SET, nullptr)) ||
            FAILED(factory->CreateDecoderFromStream(memory.Get(), nullptr,
                                                    WICDecodeMetadataCacheOnDemand,
                                                    decoder.Put())) ||
            FAILED(decoder->GetFrame(0, frame.Put())) ||
            FAILED(frame->GetSize(&width, &height)) ||
            FAILED(factory->CreateFormatConverter(converter.Put())) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGR,
                                         WICBitmapDitherTypeNone, nullptr, 0,
                                         WICBitmapPaletteTypeCustom))) {
            return nullptr;
        }
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bitmap =
            CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap && FAILED(converter->CopyPixels(nullptr, width * 4,
                                                   width * height * 4,
                                                   static_cast<BYTE*>(bits)))) {
            DeleteObject(bitmap);
            bitmap = nullptr;
        }
        return bitmap;
    }

   private:
    Ref<abi::IPdfDocument> document_;
};

}  // namespace pdfpictures
