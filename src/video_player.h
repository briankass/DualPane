// Plays a video in a window, with Windows' own media engine (the one its
// browsers use). Kept apart from the windows so it can be tried on its own.
#pragma once

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <oleauto.h>

#include <atomic>
#include <string>

// winbase.h makes these into something else.
#undef GetCurrentTime

namespace player {

// The build's headers don't have these. Methods DualPane doesn't use are only
// there to keep the others in their places.
MIDL_INTERFACE("98a1b0bb-03eb-4935-ae7c-93c1fa0e1c93")
MediaEngine : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetError(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetErrorCode(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSourceElements(IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSource(BSTR url) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSource(BSTR*) = 0;
    virtual USHORT STDMETHODCALLTYPE GetNetworkState() = 0;
    virtual int STDMETHODCALLTYPE GetPreload() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPreload(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBuffered(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE Load() = 0;
    virtual HRESULT STDMETHODCALLTYPE CanPlayType(BSTR, int*) = 0;
    virtual USHORT STDMETHODCALLTYPE GetReadyState() = 0;
    virtual BOOL STDMETHODCALLTYPE IsSeeking() = 0;
    virtual double STDMETHODCALLTYPE GetCurrentTime() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCurrentTime(double seconds) = 0;
    virtual double STDMETHODCALLTYPE GetStartTime() = 0;
    virtual double STDMETHODCALLTYPE GetDuration() = 0;
    virtual BOOL STDMETHODCALLTYPE IsPaused() = 0;
    virtual double STDMETHODCALLTYPE GetDefaultPlaybackRate() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultPlaybackRate(double) = 0;
    virtual double STDMETHODCALLTYPE GetPlaybackRate() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPlaybackRate(double) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlayed(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSeekable(IUnknown**) = 0;
    virtual BOOL STDMETHODCALLTYPE IsEnded() = 0;
    virtual BOOL STDMETHODCALLTYPE GetAutoPlay() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAutoPlay(BOOL) = 0;
    virtual BOOL STDMETHODCALLTYPE GetLoop() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLoop(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE Play() = 0;
    virtual HRESULT STDMETHODCALLTYPE Pause() = 0;
    virtual BOOL STDMETHODCALLTYPE GetMuted() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMuted(BOOL) = 0;
    virtual double STDMETHODCALLTYPE GetVolume() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetVolume(double) = 0;
    virtual BOOL STDMETHODCALLTYPE HasVideo() = 0;
    virtual BOOL STDMETHODCALLTYPE HasAudio() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNativeVideoSize(DWORD*, DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVideoAspectRatio(DWORD*, DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Shutdown() = 0;
};

MIDL_INTERFACE("4d645ace-26aa-4688-9be1-df3516990b93")
MediaEngineFactory : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateInstance(DWORD flags,
                                                     IMFAttributes* attributes,
                                                     MediaEngine** engine) = 0;
};

MIDL_INTERFACE("fee7c112-e776-42b5-9bbf-0048524e2bd5")
MediaEngineNotify : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE EventNotify(DWORD event, DWORD_PTR one,
                                                  DWORD two) = 0;
};

inline const GUID kNotifyId = {
    0xfee7c112, 0xe776, 0x42b5,
    {0x9b, 0xbf, 0x00, 0x48, 0x52, 0x4e, 0x2b, 0xd5}};
inline const GUID kFactoryId = {
    0x4d645ace, 0x26aa, 0x4688,
    {0x9b, 0xe1, 0xdf, 0x35, 0x16, 0x99, 0x0b, 0x93}};
inline const GUID kFactoryClass = {
    0xb44392da, 0x499b, 0x446b,
    {0xa4, 0xcb, 0x00, 0x5f, 0xea, 0xd0, 0xe6, 0xd5}};
inline const GUID kCallback = {
    0xc60381b8, 0x83a4, 0x41f8,
    {0xa3, 0xd0, 0xde, 0x05, 0x07, 0x68, 0x49, 0xa9}};
inline const GUID kPlaybackWindow = {
    0xd988879b, 0x67c9, 0x4d92,
    {0xba, 0xa7, 0x6e, 0xad, 0xd4, 0x46, 0x03, 0x9d}};

enum Event : DWORD {
    kError = 5,
    kLoadedMetadata = 10,
    kPlaying = 13,
    kCanPlay = 14,
    kSeeked = 17,
    kEnded = 19,
    kFirstFrame = 1009,
};

class Player {
   public:
    Player() = default;
    ~Player() { Close(); }
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // Shows the video in `screen`. What happens comes to `window` as `message`,
    // with an Event in wParam. False if this PC has no media engine.
    bool Open(const std::wstring& path, HWND screen, HWND window,
              UINT message) {
        Close();
        // Loaded only now: Windows' N editions don't have it.
        static HMODULE platform = LoadLibraryExW(
            L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!platform) {
            return false;
        }
        auto startUp = reinterpret_cast<HRESULT(WINAPI*)(ULONG, DWORD)>(
            reinterpret_cast<void*>(GetProcAddress(platform, "MFStartup")));
        auto createAttributes =
            reinterpret_cast<HRESULT(WINAPI*)(IMFAttributes**, UINT32)>(
                reinterpret_cast<void*>(
                    GetProcAddress(platform, "MFCreateAttributes")));
        shutDown_ = reinterpret_cast<HRESULT(WINAPI*)()>(
            reinterpret_cast<void*>(GetProcAddress(platform, "MFShutdown")));
        if (!startUp || !createAttributes || !shutDown_ ||
            FAILED(startUp(MF_VERSION, MFSTARTUP_FULL))) {
            return false;
        }
        started_ = true;
        MediaEngineFactory* factory = nullptr;
        IMFAttributes* attributes = nullptr;
        HRESULT hr = CoCreateInstance(kFactoryClass, nullptr,
                                      CLSCTX_INPROC_SERVER, kFactoryId,
                                      reinterpret_cast<void**>(&factory));
        if (SUCCEEDED(hr)) {
            hr = createAttributes(&attributes, 2);
        }
        if (SUCCEEDED(hr)) {
            notify_ = new Notify(window, message);
            attributes->SetUnknown(kCallback, notify_);
            attributes->SetUINT64(kPlaybackWindow,
                                  reinterpret_cast<UINT_PTR>(screen));
            hr = factory->CreateInstance(0, attributes, &engine_);
        }
        if (SUCCEEDED(hr)) {
            BSTR url = SysAllocString(path.c_str());
            engine_->SetAutoPlay(FALSE);
            hr = engine_->SetSource(url);
            SysFreeString(url);
        }
        if (attributes) {
            attributes->Release();
        }
        if (factory) {
            factory->Release();
        }
        if (FAILED(hr)) {
            Close();
        }
        return SUCCEEDED(hr);
    }

    // Lets go of the file.
    void Close() {
        if (notify_) {
            notify_->Stop();
        }
        if (engine_) {
            engine_->Shutdown();
            engine_->Release();
            engine_ = nullptr;
        }
        if (notify_) {
            notify_->Release();
            notify_ = nullptr;
        }
        if (started_) {
            shutDown_();
            started_ = false;
        }
    }

    bool IsOpen() const { return engine_ != nullptr; }
    void Play() {
        if (engine_) {
            engine_->Play();
        }
    }
    void Pause() {
        if (engine_) {
            engine_->Pause();
        }
    }
    void Seek(double seconds) {
        if (engine_) {
            engine_->SetCurrentTime(seconds);
        }
    }
    void Mute(bool mute) {
        if (engine_) {
            engine_->SetMuted(mute);
        }
    }
    double Time() const { return engine_ ? engine_->GetCurrentTime() : 0; }
    bool IsSeeking() const { return engine_ && engine_->IsSeeking(); }

   private:
    // Called on the engine's own threads.
    class Notify : public MediaEngineNotify {
       public:
        Notify(HWND window, UINT message) : window_(window), message_(message) {}
        void Stop() { window_ = nullptr; }
        STDMETHODIMP QueryInterface(REFIID id, void** object) override {
            if (id == IID_IUnknown || id == kNotifyId) {
                *object = static_cast<MediaEngineNotify*>(this);
                AddRef();
                return S_OK;
            }
            *object = nullptr;
            return E_NOINTERFACE;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
        STDMETHODIMP_(ULONG) Release() override {
            ULONG left = --references_;
            if (!left) {
                delete this;
            }
            return left;
        }
        STDMETHODIMP EventNotify(DWORD event, DWORD_PTR one, DWORD) override {
            if (HWND window = window_) {
                PostMessageW(window, message_, event, static_cast<LPARAM>(one));
            }
            return S_OK;
        }

       private:
        virtual ~Notify() = default;
        std::atomic<ULONG> references_{1};
        std::atomic<HWND> window_;
        UINT message_;
    };

    MediaEngine* engine_ = nullptr;
    Notify* notify_ = nullptr;
    HRESULT(WINAPI* shutDown_)() = nullptr;
    bool started_ = false;
};

}  // namespace player
