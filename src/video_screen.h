// Shows a playing video in a window. Its pictures stay on the graphics card all
// the way, so that large ones play smoothly at any size, and whatever goes on
// top of them is drawn there too.
#pragma once

#include <windows.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <d3d10.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>

#include <atomic>
#include <memory>
#include <thread>

#include "video_player.h"

namespace player {

class Screen {
   public:
    Screen() = default;
    ~Screen() { Close(); }
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

    // Without `hardware`, the processor does the graphics card's work.
    bool Open(HWND window, bool hardware) {
        Close();
        static HMODULE direct3d = LoadLibraryExW(
            L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto createDevice =
            direct3d ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
                           reinterpret_cast<void*>(
                               GetProcAddress(direct3d, "D3D11CreateDevice")))
                     : nullptr;
        if (!createDevice ||
            FAILED(createDevice(
                nullptr,
                hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,
                nullptr,
                D3D11_CREATE_DEVICE_VIDEO_SUPPORT |
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &context_))) {
            Close();
            return false;
        }
        ID3D10Multithread* threads = nullptr;
        IDXGIDevice* graphics = nullptr;
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory2* factory = nullptr;
        HRESULT hr = device_->QueryInterface(IID_PPV_ARGS(&threads));
        if (SUCCEEDED(hr)) {
            // The media engine uses it from its own threads.
            threads->SetMultithreadProtected(TRUE);
            hr = device_->QueryInterface(IID_PPV_ARGS(&graphics));
        }
        if (SUCCEEDED(hr)) {
            hr = graphics->GetAdapter(&adapter);
        }
        if (SUCCEEDED(hr)) {
            hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        }
        if (SUCCEEDED(hr)) {
            DXGI_SWAP_CHAIN_DESC1 about = {};
            about.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            about.SampleDesc.Count = 1;
            about.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            about.BufferCount = 2;
            about.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            hr = factory->CreateSwapChainForHwnd(device_, window, &about,
                                                 nullptr, nullptr, &chain_);
        }
        if (SUCCEEDED(hr)) {
            // Alt+Enter is DualPane's.
            factory->MakeWindowAssociation(
                window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        }
        Drop(factory);
        Drop(adapter);
        Drop(graphics);
        Drop(threads);
        if (FAILED(hr)) {
            Close();
        }
        return SUCCEEDED(hr);
    }

    void Close() {
        ForgetFrame();
        ForgetBack();
        Drop(chain_);
        if (context_) {
            context_->ClearState();
            context_->Flush();
        }
        Drop(context_);
        Drop(device_);
        size_ = {};
    }

    ID3D11Device* Device() const { return device_; }
    bool HasFrame() const { return hasFrame_; }
    void ForgetFrame() {
        Drop(frame_);
        frameSize_ = {};
        hasFrame_ = false;
    }

    // Keeps the player's current picture, at the size it's shown at.
    bool TakeFrame(Player& player, SIZE size) {
        if (!device_ || size.cx <= 0 || size.cy <= 0) {
            return false;
        }
        if (!frame_ || size.cx != frameSize_.cx || size.cy != frameSize_.cy) {
            D3D11_TEXTURE2D_DESC about = {};
            about.Width = size.cx;
            about.Height = size.cy;
            about.MipLevels = about.ArraySize = 1;
            about.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            about.SampleDesc.Count = 1;
            about.BindFlags =
                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* fresh = nullptr;
            if (FAILED(device_->CreateTexture2D(&about, nullptr, &fresh))) {
                return false;
            }
            Drop(frame_);
            frame_ = fresh;
            frameSize_ = size;
            hasFrame_ = false;
        }
        hasFrame_ = player.CopyTo(frame_, size) || hasFrame_;
        return hasFrame_;
    }

    // Starts drawing: black, with the kept picture in the middle. What's
    // returned draws on top, until End. nullptr if it can't.
    ID2D1RenderTarget* Begin(ID2D1Factory* factory, SIZE size) {
        size.cx = std::max(1L, size.cx);
        size.cy = std::max(1L, size.cy);
        if (!chain_) {
            return nullptr;
        }
        if (!target_ || size.cx != size_.cx || size.cy != size_.cy) {
            ForgetBack();
            context_->ClearState();
            IDXGISurface* surface = nullptr;
            D2D1_RENDER_TARGET_PROPERTIES about = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                  D2D1_ALPHA_MODE_IGNORE),
                96, 96);
            HRESULT hr = chain_->ResizeBuffers(0, size.cx, size.cy,
                                               DXGI_FORMAT_UNKNOWN, 0);
            if (SUCCEEDED(hr)) {
                hr = chain_->GetBuffer(0, IID_PPV_ARGS(&back_));
            }
            if (SUCCEEDED(hr)) {
                hr = device_->CreateRenderTargetView(back_, nullptr, &view_);
            }
            if (SUCCEEDED(hr)) {
                hr = back_->QueryInterface(IID_PPV_ARGS(&surface));
            }
            if (SUCCEEDED(hr)) {
                hr = factory->CreateDxgiSurfaceRenderTarget(surface, &about,
                                                            &target_);
            }
            Drop(surface);
            if (FAILED(hr)) {
                ForgetBack();
                return nullptr;
            }
            size_ = size;
        }
        const float black[4] = {0, 0, 0, 1};
        context_->ClearRenderTargetView(view_, black);
        if (hasFrame_) {
            // While the window changes size, the picture may not fit yet.
            LONG x = (size.cx - frameSize_.cx) / 2;
            LONG y = (size.cy - frameSize_.cy) / 2;
            D3D11_BOX part = {
                static_cast<UINT>(std::max(0L, -x)),
                static_cast<UINT>(std::max(0L, -y)), 0,
                static_cast<UINT>(std::min(frameSize_.cx, size.cx - x)),
                static_cast<UINT>(std::min(frameSize_.cy, size.cy - y)), 1};
            context_->CopySubresourceRegion(back_, 0, std::max(0L, x),
                                            std::max(0L, y), 0, frame_, 0,
                                            &part);
        }
        target_->BeginDraw();
        return target_;
    }

    // Shows it. False if the graphics card was reset, and it has to be opened
    // again.
    bool End() {
        HRESULT drawn = target_->EndDraw();
        HRESULT shown = chain_->Present(0, 0);
        return SUCCEEDED(drawn) && SUCCEEDED(shown);
    }

   private:
    template <typename T>
    static void Drop(T*& object) {
        if (object) {
            object->Release();
            object = nullptr;
        }
    }
    void ForgetBack() {
        Drop(target_);
        Drop(view_);
        Drop(back_);
    }

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    IDXGISwapChain1* chain_ = nullptr;
    ID3D11Texture2D* back_ = nullptr;
    ID3D11RenderTargetView* view_ = nullptr;
    ID2D1RenderTarget* target_ = nullptr;
    ID3D11Texture2D* frame_ = nullptr;
    SIZE size_ = {};
    SIZE frameSize_ = {};
    bool hasFrame_ = false;
};

// Sends a window a message each time the screen is about to show a new picture.
// Timers aren't exact enough for a video. The next one only comes after Done.
class Beat {
   public:
    ~Beat() { Stop(); }

    void Start(HWND window, UINT message) {
        if (!state_) {
            state_ = std::make_shared<State>();
            std::thread([state = state_, window, message] {
                while (!state->stop) {
                    ULONGLONG from = GetTickCount64();
                    if (FAILED(DwmFlush()) || GetTickCount64() == from) {
                        Sleep(5);  // The screen may be off
                    }
                    if (!state->waiting.exchange(true) &&
                        !PostMessageW(window, message, 0, 0)) {
                        return;
                    }
                }
            }).detach();
        }
    }
    void Done() {
        if (state_) {
            state_->waiting = false;
        }
    }
    void Stop() {
        if (state_) {
            state_->stop = true;
            state_.reset();
        }
    }

   private:
    struct State {
        std::atomic<bool> stop{false};
        std::atomic<bool> waiting{false};
    };
    std::shared_ptr<State> state_;
};

}  // namespace player
