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

#include "text_fixes.h"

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
    for (Line& line : result.lines) {
        std::vector<std::wstring> texts;
        for (const Word& word : line.words) {
            texts.push_back(word.text);
        }
        textfixes::FixLoneOnes(texts);
        for (size_t i = 0; i < texts.size(); i++) {
            line.words[i].text = std::move(texts[i]);
        }
    }
    result.state = State::Done;
    return result;
}

// Letters and digits only, for comparing words
inline std::wstring LettersOf(const std::wstring& word) {
    std::wstring letters;
    for (wchar_t c : word) {
        if (iswalnum(c)) {
            letters += static_cast<wchar_t>(towlower(c));
        }
    }
    return letters;
}

// Reads a small part of a picture in several sizes and contrasts. For text that
// Read misses in the whole picture. Print comes out the same most of the time.
// What can't really be read comes out differently each time, so then there are
// no lines in the result.
inline Result ReadClosely(const BYTE* pixels, UINT width, UINT height,
                          const std::atomic<bool>& cancel) {
    constexpr int kEdge = 40;
    // Gray levels, stretched so that the darkest and lightest parts are black
    // and white, with dark letters: the edge is taken to be the background.
    std::vector<BYTE> gray(static_cast<size_t>(width) * height);
    std::vector<BYTE> edge;
    size_t levels[256] = {};
    for (UINT y = 0; y < height; y++) {
        for (UINT x = 0; x < width; x++) {
            const BYTE* p = pixels + (static_cast<size_t>(y) * width + x) * 4;
            BYTE level = static_cast<BYTE>((p[0] * 29 + p[1] * 150 + p[2] * 77) >> 8);
            gray[static_cast<size_t>(y) * width + x] = level;
            levels[level]++;
            if (x == 0 || y == 0 || x + 1 == width || y + 1 == height) {
                edge.push_back(level);
            }
        }
    }
    std::nth_element(edge.begin(), edge.begin() + edge.size() / 2, edge.end());
    int background = edge[edge.size() / 2];
    int low = 0;
    int high = 255;
    size_t skip = gray.size() / 200;
    for (size_t sum = 0; low < 255 && (sum += levels[low]) <= skip;) {
        low++;
    }
    for (size_t sum = 0; high > low && (sum += levels[high]) <= skip;) {
        high--;
    }
    int range = std::max(1, high - low);
    bool invert = background - low < high - background;
    for (BYTE& level : gray) {
        int value = std::clamp((level - low) * 255 / range, 0, 255);
        level = static_cast<BYTE>(invert ? 255 - value : value);
    }
    // The level that best parts the letters from what's behind them (Otsu)
    size_t counts[256] = {};
    double total = 0;
    for (BYTE level : gray) {
        counts[level]++;
        total += level;
    }
    int split = 128;
    double best = -1;
    double below = 0;
    double belowSum = 0;
    for (int i = 0; i < 255; i++) {
        below += static_cast<double>(counts[i]);
        belowSum += static_cast<double>(counts[i]) * i;
        double above = static_cast<double>(gray.size()) - below;
        if (below > 0 && above > 0) {
            double apart = belowSum / below - (total - belowSum) / above;
            double value = below * above * apart * apart;
            if (value > best) {
                best = value;
                split = i;
            }
        }
    }

    struct Try {
        Result result;
        std::vector<std::wstring> words;
    };
    std::vector<Try> tries;
    Result failed;
    std::vector<double> sizes;
    double most = 2400.0 / std::max(width, height);
    for (double size : {1.0, 1.5, 2.0, 3.0, 4.0, 5.0}) {
        size = std::min(size, most);
        if ((sizes.empty() || size > sizes.back() * 1.2) &&
            (height * size >= 24 || size == most || size >= 5)) {
            sizes.push_back(size);
        }
    }
    for (double size : sizes) {
        UINT w = std::max(1u, static_cast<UINT>(width * size));
        UINT h = std::max(1u, static_cast<UINT>(height * size));
        UINT fullW = w + 2 * kEdge;
        UINT fullH = h + 2 * kEdge;
        // 0: as it is, 1: gray with more contrast, 2: black on white
        for (int look = 0; look < 3; look++) {
            if (cancel) {
                return failed;
            }
            std::vector<BYTE> picture(static_cast<size_t>(fullW) * fullH * 4);
            for (UINT y = 0; y < fullH; y++) {
                for (UINT x = 0; x < fullW; x++) {
                    // Around it, the edge goes on.
                    double sx = std::clamp((x - static_cast<double>(kEdge) + 0.5) /
                                               size - 0.5, 0.0, width - 1.0);
                    double sy = std::clamp((y - static_cast<double>(kEdge) + 0.5) /
                                               size - 0.5, 0.0, height - 1.0);
                    UINT x0 = static_cast<UINT>(sx);
                    UINT y0 = static_cast<UINT>(sy);
                    UINT x1 = std::min(x0 + 1, width - 1);
                    UINT y1 = std::min(y0 + 1, height - 1);
                    double fx = sx - x0;
                    double fy = sy - y0;
                    auto mix = [&](auto at) {
                        return (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) +
                               (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                    };
                    BYTE* p = &picture[(static_cast<size_t>(y) * fullW + x) * 4];
                    if (look == 0) {
                        for (int c = 0; c < 3; c++) {
                            p[c] = static_cast<BYTE>(mix([&](UINT px, UINT py) {
                                return static_cast<double>(
                                    pixels[(static_cast<size_t>(py) * width + px) * 4 + c]);
                            }));
                        }
                    } else {
                        double level = mix([&](UINT px, UINT py) {
                            return static_cast<double>(
                                gray[static_cast<size_t>(py) * width + px]);
                        });
                        if (look == 2) {
                            level = std::clamp((level - split) * 6 + 128, 0.0, 255.0);
                        }
                        p[0] = p[1] = p[2] = static_cast<BYTE>(level);
                    }
                    p[3] = 255;
                }
            }
            Try attempt;
            attempt.result = Read(picture.data(), fullW, fullH, cancel);
            if (attempt.result.state != State::Done) {
                failed = std::move(attempt.result);
                continue;
            }
            for (Line& line : attempt.result.lines) {
                for (Word& word : line.words) {
                    for (int i = 0; i < 4; i++) {
                        word.x[i] = (word.x[i] * fullW - kEdge) / w;
                        word.y[i] = (word.y[i] * fullH - kEdge) / h;
                    }
                }
            }
            tries.push_back(std::move(attempt));
        }
    }
    if (tries.empty()) {
        return failed;
    }
    for (Try& attempt : tries) {
        for (Line& line : attempt.result.lines) {
            for (Word& word : line.words) {
                std::wstring percent = textfixes::PercentOf(word.text);
                if (!percent.empty()) {
                    word.text = percent;
                }
                attempt.words.push_back(LettersOf(word.text));
            }
        }
    }
    constexpr int kEnough = 3;
    size_t chosen = 0;
    size_t chosenScore = 0;
    for (size_t i = 0; i < tries.size(); i++) {
        size_t score = 0;
        size_t agreed = 0;
        size_t all = 0;
        for (const std::wstring& word : tries[i].words) {
            int same = 0;
            for (const Try& other : tries) {
                same += std::find(other.words.begin(), other.words.end(), word) !=
                        other.words.end();
            }
            all += word.size();
            if (same >= kEnough) {
                agreed += word.size();
                score += word.size() * static_cast<size_t>(same);
            }
        }
        if (agreed * 3 >= all * 2 && score > chosenScore) {
            chosenScore = score;
            chosen = i;
        }
    }
    if (chosenScore == 0) {
        tries[chosen].result.lines.clear();
    }
    return std::move(tries[chosen].result);
}

}  // namespace picturetext
