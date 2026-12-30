// Plays a video with Windows' own media engine (the one its browsers use), and
// hands over its pictures one by one, so that they can be drawn turned, or with
// something on top. Kept apart from the windows so it can be tried on its own.
#pragma once

#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <oleauto.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cstring>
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
    virtual HRESULT STDMETHODCALLTYPE TransferVideoFrame(IUnknown* surface,
                                                         const void* from,
                                                         const RECT* to,
                                                         const void* border) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnVideoStreamTick(LONGLONG* time) = 0;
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
inline const GUID kOutputFormat = {
    0x5066893c, 0x8cf9, 0x42bc,
    {0x8b, 0x8a, 0x47, 0x22, 0x12, 0xe5, 0x27, 0x26}};
inline const GUID kDeviceManager = {
    0x065702da, 0x1094, 0x486d,
    {0x86, 0x17, 0xee, 0x7c, 0xc4, 0xee, 0x46, 0x48}};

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

    // What happens comes to `window` as `message`, with an Event in wParam.
    // `hardware` uses the graphics card, which large videos need to play
    // smoothly. With a `device`, it's used instead, for CopyTo. False if this
    // PC has no media engine.
    bool Open(const std::wstring& path, HWND window, UINT message,
              bool hardware, ID3D11Device* device = nullptr) {
        Close();
        // Loaded only now: Windows' N editions don't have it.
        static HMODULE platform = LoadLibraryExW(
            L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!platform) {
            return false;
        }
        auto startUp = Find<HRESULT(WINAPI*)(ULONG, DWORD)>(platform,
                                                            "MFStartup");
        auto createAttributes = Find<HRESULT(WINAPI*)(IMFAttributes**, UINT32)>(
            platform, "MFCreateAttributes");
        shutDown_ = Find<HRESULT(WINAPI*)()>(platform, "MFShutdown");
        if (!startUp || !createAttributes || !shutDown_ ||
            FAILED(startUp(MF_VERSION, MFSTARTUP_FULL))) {
            return false;
        }
        started_ = true;
        IMFDXGIDeviceManager* manager =
            device     ? CreateManager(platform, device)
            : hardware ? CreateDevice(platform)
                       : nullptr;
        MediaEngineFactory* factory = nullptr;
        IMFAttributes* attributes = nullptr;
        HRESULT hr = CoCreateInstance(kFactoryClass, nullptr,
                                      CLSCTX_INPROC_SERVER, kFactoryId,
                                      reinterpret_cast<void**>(&factory));
        if (SUCCEEDED(hr)) {
            hr = createAttributes(&attributes, 3);
        }
        if (SUCCEEDED(hr)) {
            notify_ = new Notify(window, message);
            attributes->SetUnknown(kCallback, notify_);
            attributes->SetUINT32(kOutputFormat, DXGI_FORMAT_B8G8R8A8_UNORM);
            if (manager) {
                attributes->SetUnknown(kDeviceManager, manager);
            }
            hr = factory->CreateInstance(0, attributes, &engine_);
        }
        if (SUCCEEDED(hr)) {
            BSTR url = SysAllocString(path.c_str());
            engine_->SetAutoPlay(FALSE);
            hr = engine_->SetSource(url);
            SysFreeString(url);
        }
        Drop(attributes);
        Drop(factory);
        Drop(manager);
        if (FAILED(hr)) {
            Close();
        }
        return SUCCEEDED(hr);
    }

    // Whether there's a new picture to show since the last time.
    bool HasNewFrame() {
        LONGLONG time;
        return engine_ && engine_->OnVideoStreamTick(&time) == S_OK;
    }

    // Copies the current picture, stretched to this size, as rows of blue,
    // green, red and an unused byte, from the top. False if it can't.
    bool CopyFrame(SIZE size, void* bits) {
        if (!engine_ || size.cx <= 0 || size.cy <= 0) {
            return false;
        }
        if (size.cx != size_.cx || size.cy != size_.cy) {
            DropSurfaces();
            size_ = size;
        }
        return device_ ? CopyFromCard(bits) : CopyFromMemory(bits);
    }

    // Copies the current picture to a texture of the device it was opened
    // with, stretched to this size.
    bool CopyTo(IUnknown* texture, SIZE size) {
        RECT all = {0, 0, size.cx, size.cy};
        const BYTE black[4] = {0, 0, 0, 255};
        return engine_ && SUCCEEDED(engine_->TransferVideoFrame(
                              texture, nullptr, &all, black));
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
        DropSurfaces();
        Drop(context_);
        Drop(device_);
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
    void SetSpeed(double speed) {
        if (engine_) {
            // The first is what it goes back to when it plays again.
            engine_->SetDefaultPlaybackRate(speed);
            engine_->SetPlaybackRate(speed);
        }
    }
    void SetVolume(double volume) {
        if (engine_) {
            engine_->SetVolume(std::clamp(volume, 0.0, 1.0));
        }
    }
    double Time() const { return engine_ ? engine_->GetCurrentTime() : 0; }
    bool IsSeeking() const { return engine_ && engine_->IsSeeking(); }
    // In seconds; 0 if it isn't known
    double Length() const {
        double length = engine_ ? engine_->GetDuration() : 0;
        return length > 0 && length < 1e8 ? length : 0;
    }
    bool HasPicture() const { return engine_ && engine_->HasVideo(); }
    bool HasSound() const { return engine_ && engine_->HasAudio(); }
    // As it's meant to be shown, turned if the file says so
    SIZE Shape() const {
        DWORD width = 0, height = 0, across = 0, down = 0;
        if (!engine_ || FAILED(engine_->GetNativeVideoSize(&width, &height)) ||
            !width || !height) {
            return {};
        }
        if (SUCCEEDED(engine_->GetVideoAspectRatio(&across, &down)) && across &&
            down) {
            width = static_cast<DWORD>(
                static_cast<double>(height) * across / down + 0.5);
        }
        return {static_cast<LONG>(width), static_cast<LONG>(height)};
    }

   private:
    template <typename T>
    static T Find(HMODULE module, const char* name) {
        return reinterpret_cast<T>(
            reinterpret_cast<void*>(GetProcAddress(module, name)));
    }
    template <typename T>
    static void Drop(T*& object) {
        if (object) {
            object->Release();
            object = nullptr;
        }
    }

    // Sets device_ and context_. Returns nullptr without them if this PC's
    // graphics card isn't up to it.
    IMFDXGIDeviceManager* CreateDevice(HMODULE platform) {
        static HMODULE direct3d = LoadLibraryExW(
            L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto createDevice =
            direct3d ? Find<PFN_D3D11_CREATE_DEVICE>(direct3d,
                                                     "D3D11CreateDevice")
                     : nullptr;
        if (!createDevice) {
            return nullptr;
        }
        HRESULT hr = createDevice(
            nullptr, kDriver, nullptr,
            D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &context_);
        // The engine uses it from its own threads.
        ID3D10Multithread* threads = nullptr;
        if (SUCCEEDED(hr)) {
            hr = device_->QueryInterface(IID_PPV_ARGS(&threads));
        }
        if (SUCCEEDED(hr)) {
            threads->SetMultithreadProtected(TRUE);
            threads->Release();
        }
        IMFDXGIDeviceManager* manager =
            SUCCEEDED(hr) ? CreateManager(platform, device_) : nullptr;
        if (!manager) {
            Drop(context_);
            Drop(device_);
        }
        return manager;
    }

    static IMFDXGIDeviceManager* CreateManager(HMODULE platform,
                                               ID3D11Device* device) {
        auto createManager =
            Find<HRESULT(WINAPI*)(UINT*, IMFDXGIDeviceManager**)>(
                platform, "MFCreateDXGIDeviceManager");
        IMFDXGIDeviceManager* manager = nullptr;
        UINT token = 0;
        if (createManager && SUCCEEDED(createManager(&token, &manager)) &&
            FAILED(manager->ResetDevice(device, token))) {
            Drop(manager);
        }
        return manager;
    }

    void DropSurfaces() {
        Drop(target_);
        Drop(readable_);
        Drop(bitmap_);
        size_ = {};
    }

    bool CopyFromCard(void* bits) {
        if (!readable_) {
            D3D11_TEXTURE2D_DESC about = {};
            about.Width = size_.cx;
            about.Height = size_.cy;
            about.MipLevels = about.ArraySize = 1;
            about.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            about.SampleDesc.Count = 1;
            about.BindFlags =
                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device_->CreateTexture2D(&about, nullptr, &target_))) {
                return false;
            }
            about.BindFlags = 0;
            about.Usage = D3D11_USAGE_STAGING;
            about.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device_->CreateTexture2D(&about, nullptr, &readable_))) {
                Drop(target_);
                return false;
            }
        }
        if (!Transfer(target_)) {
            return false;
        }
        context_->CopyResource(readable_, target_);
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(context_->Map(readable_, 0, D3D11_MAP_READ, 0, &mapped))) {
            return false;
        }
        CopyRows(bits, mapped.pData, mapped.RowPitch);
        context_->Unmap(readable_, 0);
        return true;
    }

    bool CopyFromMemory(void* bits) {
        if (!bitmap_) {
            IWICImagingFactory* factory = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                           CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&factory)))) {
                factory->CreateBitmap(size_.cx, size_.cy,
                                      GUID_WICPixelFormat32bppPBGRA,
                                      WICBitmapCacheOnDemand, &bitmap_);
                factory->Release();
            }
        }
        if (!bitmap_ || !Transfer(bitmap_)) {
            return false;
        }
        IWICBitmapLock* lock = nullptr;
        if (FAILED(bitmap_->Lock(nullptr, WICBitmapLockRead, &lock))) {
            return false;
        }
        UINT stride = 0, length = 0;
        BYTE* data = nullptr;
        lock->GetStride(&stride);
        bool ok = SUCCEEDED(lock->GetDataPointer(&length, &data));
        if (ok) {
            CopyRows(bits, data, stride);
        }
        lock->Release();
        return ok;
    }

    bool Transfer(IUnknown* surface) {
        RECT all = {0, 0, size_.cx, size_.cy};
        const BYTE black[4] = {0, 0, 0, 255};
        return SUCCEEDED(
            engine_->TransferVideoFrame(surface, nullptr, &all, black));
    }

    void CopyRows(void* to, const void* from, UINT stride) const {
        size_t row = static_cast<size_t>(size_.cx) * 4;
        for (LONG y = 0; y < size_.cy; y++) {
            memcpy(static_cast<BYTE*>(to) + y * row,
                   static_cast<const BYTE*>(from) + static_cast<size_t>(y) * stride,
                   row);
        }
    }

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

#ifdef PLAYER_TEST_WARP
    static constexpr D3D_DRIVER_TYPE kDriver = D3D_DRIVER_TYPE_WARP;
#else
    static constexpr D3D_DRIVER_TYPE kDriver = D3D_DRIVER_TYPE_HARDWARE;
#endif

    MediaEngine* engine_ = nullptr;
    Notify* notify_ = nullptr;
    HRESULT(WINAPI* shutDown_)() = nullptr;
    bool started_ = false;

    // For its pictures: on the graphics card, or else in memory
    SIZE size_ = {};
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11Texture2D* target_ = nullptr;
    ID3D11Texture2D* readable_ = nullptr;
    IWICBitmap* bitmap_ = nullptr;
};

}  // namespace player
