// Reading the text in a picture with the text reader that's part of Windows
// (Windows.Media.Ocr). Everything happens on this PC.
//
// MinGW has no headers for it, so the few interfaces it takes are written out
// here. Call these on a background thread where COM is initialized.

#pragma once

#include <windows.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace picturetext {

struct Word {
    std::wstring text;
    // Its corners, clockwise from the top left, from 0 to 1 across the picture
    double x[4] = {};
    double y[4] = {};
};

struct Line {
    std::vector<Word> words;
};

enum class State {
    Done,
    NoReader,  // Windows can't read any of the user's languages
    Failed,
};

struct Result {
    State state = State::Failed;
    HRESULT error = S_OK;
    std::vector<Line> lines;
    std::wstring language;
};

namespace abi {

struct Rect {
    float x, y, width, height;
};

struct IVectorView : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, IUnknown** item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* size) = 0;
};

struct IReferenceDouble : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Value(double* value) = 0;
};

struct IOcrWord : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_BoundingRect(Rect* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IOcrLine : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(IVectorView** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IOcrResult : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(IVectorView** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TextAngle(IReferenceDouble** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IAsyncResult : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IOcrResult** result) = 0;
};

struct IAsyncState : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(INT32* status) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* error) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

struct ILanguage : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_LanguageTag(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING* value) = 0;
};

struct IOcrEngine : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(IInspectable* bitmap,
                                                     IAsyncResult** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RecognizerLanguage(ILanguage** value) = 0;
};

struct IOcrEngineStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE
    get_AvailableRecognizerLanguages(IVectorView** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(IUnknown* language,
                                                          boolean* result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(IUnknown* language,
                                                            IOcrEngine** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE
    TryCreateFromUserProfileLanguages(IOcrEngine** result) = 0;
};

struct IBuffer : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Capacity(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Length(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Length(UINT32 value) = 0;
};

struct IBufferFactory : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(UINT32 capacity, IBuffer** value) = 0;
};

struct IBufferBytes : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Buffer(BYTE** value) = 0;
};

struct ISoftwareBitmap : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_BitmapPixelFormat(INT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BitmapAlphaMode(INT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PixelWidth(INT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PixelHeight(INT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsReadOnly(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DpiX(double value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DpiX(double* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DpiY(double value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DpiY(double* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE LockBuffer(INT32 mode, IUnknown** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyTo(ISoftwareBitmap* bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyFromBuffer(IBuffer* buffer) = 0;
};

struct ISoftwareBitmapFactory : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(INT32 format, INT32 width,
                                             INT32 height,
                                             ISoftwareBitmap** value) = 0;
};

constexpr IID kOcrEngineStatics = {
    0x5bffa85a, 0x3384, 0x3540, {0x99, 0x40, 0x69, 0x91, 0x20, 0xd4, 0x28, 0xa8}};
constexpr IID kSoftwareBitmapFactory = {
    0xc99feb69, 0x2d62, 0x4d47, {0xa6, 0xb3, 0x4f, 0xdb, 0x6a, 0x07, 0xfd, 0xf8}};
constexpr IID kBufferFactory = {
    0x71af914d, 0xc10f, 0x484b, {0xbc, 0x50, 0x14, 0xbc, 0x62, 0x3b, 0x3a, 0x27}};
constexpr IID kBufferBytes = {
    0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
constexpr IID kAsyncInfo = {
    0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

}  // namespace abi

// Releases an interface at the end.
template <typename T>
class Ref {
public:
    Ref() = default;
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() {
        if (p_) {
            p_->Release();
        }
    }
    T** Put() { return &p_; }
    IUnknown** PutUnknown() { return reinterpret_cast<IUnknown**>(&p_); }
    void** PutVoid() { return reinterpret_cast<void**>(&p_); }
    T* Get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T* p_ = nullptr;
};

inline std::wstring TakeString(HSTRING string) {
    UINT32 length = 0;
    PCWSTR text = WindowsGetStringRawBuffer(string, &length);
    std::wstring result(text, length);
    WindowsDeleteString(string);
    return result;
}

template <typename T>
HRESULT GetFactory(PCWSTR name, const IID& iid, Ref<T>& result) {
    HSTRING string = nullptr;
    HRESULT hr = WindowsCreateString(name, static_cast<UINT32>(wcslen(name)), &string);
    if (SUCCEEDED(hr)) {
        hr = RoGetActivationFactory(string, iid, result.PutVoid());
        WindowsDeleteString(string);
    }
    return hr;
}

// Chinese and Japanese are written without spaces between words.
inline bool IsWrittenTogether(wchar_t c) {
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFF00 && c <= 0xFFEF);
}

inline bool NeedsSpace(const std::wstring& before, const std::wstring& after) {
    return !before.empty() && !after.empty() &&
           !(IsWrittenTogether(before.back()) && IsWrittenTogether(after.front()));
}

// Prices at the far right of a receipt come as lines of their own. This puts
// them behind what's to the left of them. Columns of text stay apart.
inline void JoinPrices(std::vector<Line>& lines) {
    auto middle = [](const Line& line) {
        const Word& first = line.words.front();
        const Word& last = line.words.back();
        return std::pair{(first.y[0] + first.y[3]) / 2, (last.y[1] + last.y[2]) / 2};
    };
    for (size_t i = 0; i < lines.size();) {
        const Line& price = lines[i];
        size_t letters = 0;
        size_t digits = 0;
        for (const Word& word : price.words) {
            for (wchar_t c : word.text) {
                letters += iswalpha(c) != 0;
                digits += iswdigit(c) != 0;
            }
        }
        size_t best = lines.size();
        double nearest = 2;
        if (price.words.size() <= 2 && digits > 0 && letters <= 1) {
            double y = middle(price).first;
            double height = price.words[0].y[3] - price.words[0].y[0];
            double left = price.words[0].x[0];
            for (size_t k = 0; k < lines.size(); k++) {
                if (k == i) {
                    continue;
                }
                double gap = left - lines[k].words.back().x[1];
                if (gap > 0 && gap < nearest &&
                    std::abs(middle(lines[k]).second - y) < height * 0.6) {
                    nearest = gap;
                    best = k;
                }
            }
        }
        if (best == lines.size()) {
            i++;
            continue;
        }
        std::vector<Word> words = std::move(lines[i].words);
        std::move(words.begin(), words.end(), std::back_inserter(lines[best].words));
        lines.erase(lines.begin() + static_cast<ptrdiff_t>(i));
    }
}

// Pixels are blue, green, red and one unused byte, the right way up.
inline Result Read(const BYTE* pixels, UINT width, UINT height,
                   const std::atomic<bool>& cancel) {
    using namespace abi;
    Result result;
    auto fail = [&](HRESULT hr) {
        result.state = State::Failed;
        result.error = hr;
        return result;
    };
    Ref<IOcrEngineStatics> engines;
    Ref<IOcrEngine> engine;
    HRESULT hr = GetFactory(L"Windows.Media.Ocr.OcrEngine", kOcrEngineStatics, engines);
    if (FAILED(hr)) {
        return fail(hr);
    }
    engines->TryCreateFromUserProfileLanguages(engine.Put());
    if (!engine) {
        // Any language is better than none: digits and many letters are shared.
        Ref<IVectorView> languages;
        Ref<ILanguage> language;
        if (SUCCEEDED(engines->get_AvailableRecognizerLanguages(languages.Put())) &&
            SUCCEEDED(languages->GetAt(0, language.PutUnknown())) && language) {
            engines->TryCreateFromLanguage(language.Get(), engine.Put());
        }
    }
    if (!engine) {
        result.state = State::NoReader;
        return result;
    }
    Ref<ILanguage> language;
    HSTRING text = nullptr;
    if (SUCCEEDED(engine->get_RecognizerLanguage(language.Put())) && language &&
        SUCCEEDED(language->get_DisplayName(&text))) {
        result.language = TakeString(text);
    }

    Ref<IBufferFactory> buffers;
    Ref<IBuffer> buffer;
    Ref<IBufferBytes> bytes;
    Ref<ISoftwareBitmapFactory> bitmaps;
    Ref<ISoftwareBitmap> bitmap;
    BYTE* data = nullptr;
    UINT32 size = width * height * 4;
    constexpr INT32 kBgra8 = 87;
    if (FAILED(hr = GetFactory(L"Windows.Storage.Streams.Buffer", kBufferFactory,
                               buffers)) ||
        FAILED(hr = buffers->Create(size, buffer.Put())) ||
        FAILED(hr = buffer->QueryInterface(kBufferBytes, bytes.PutVoid())) ||
        FAILED(hr = bytes->Buffer(&data))) {
        return fail(hr);
    }
    memcpy(data, pixels, size);
    if (FAILED(hr = buffer->put_Length(size)) ||
        FAILED(hr = GetFactory(L"Windows.Graphics.Imaging.SoftwareBitmap",
                               kSoftwareBitmapFactory, bitmaps)) ||
        FAILED(hr = bitmaps->Create(kBgra8, static_cast<INT32>(width),
                                    static_cast<INT32>(height), bitmap.Put())) ||
        FAILED(hr = bitmap->CopyFromBuffer(buffer.Get()))) {
        return fail(hr);
    }

    Ref<IAsyncResult> reading;
    Ref<IAsyncState> state;
    if (FAILED(hr = engine->RecognizeAsync(bitmap.Get(), reading.Put())) ||
        FAILED(hr = reading->QueryInterface(kAsyncInfo, state.PutVoid()))) {
        return fail(hr);
    }
    INT32 status = 0;  // Started
    while (SUCCEEDED(hr = state->get_Status(&status)) && status == 0) {
        if (cancel) {
            state->Cancel();
            return fail(E_ABORT);
        }
        Sleep(5);
    }
    Ref<IOcrResult> read;
    if (FAILED(hr) || FAILED(hr = reading->GetResults(read.Put())) || !read) {
        return fail(FAILED(hr) ? hr : E_FAIL);
    }

    // Windows straightens a slanted picture first, around its middle, and its
    // places are in the straightened one.
    double angle = 0;
    Ref<IReferenceDouble> angleValue;
    if (SUCCEEDED(read->get_TextAngle(angleValue.Put())) && angleValue) {
        angleValue->get_Value(&angle);
    }
    double radians = angle * 3.14159265358979 / 180;
    double turnX = std::cos(radians);
    double turnY = std::sin(radians);

    Ref<IVectorView> lines;
    UINT32 lineCount = 0;
    if (FAILED(hr = read->get_Lines(lines.Put())) ||
        FAILED(hr = lines->get_Size(&lineCount))) {
        return fail(hr);
    }
    for (UINT32 i = 0; i < lineCount; i++) {
        Ref<IOcrLine> line;
        Ref<IVectorView> words;
        UINT32 wordCount = 0;
        if (FAILED(lines->GetAt(i, line.PutUnknown())) ||
            FAILED(line->get_Words(words.Put())) ||
            FAILED(words->get_Size(&wordCount))) {
            continue;
        }
        Line found;
        for (UINT32 k = 0; k < wordCount; k++) {
            Ref<IOcrWord> word;
            Rect box = {};
            if (FAILED(words->GetAt(k, word.PutUnknown())) ||
                FAILED(word->get_BoundingRect(&box)) ||
                FAILED(word->get_Text(&text))) {
                continue;
            }
            Word added;
            added.text = TakeString(text);
            if (added.text.empty()) {
                continue;
            }
            for (int corner = 0; corner < 4; corner++) {
                double x = box.x + (corner == 1 || corner == 2 ? box.width : 0) -
                           width / 2.0;
                double y = box.y + (corner >= 2 ? box.height : 0) - height / 2.0;
                added.x[corner] = (x * turnX - y * turnY) / width + 0.5;
                added.y[corner] = (x * turnY + y * turnX) / height + 0.5;
            }
            found.words.push_back(std::move(added));
        }
        if (!found.words.empty()) {
            result.lines.push_back(std::move(found));
        }
    }
    JoinPrices(result.lines);
    result.state = State::Done;
    return result;
}

}  // namespace picturetext
