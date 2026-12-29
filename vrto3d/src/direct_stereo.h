// SPDX-License-Identifier: LGPL-3.0-or-later
// Windows only. Called under Dx11Renderer's context_mutex_.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>

class DirectStereo {
    // See tools/direct_stereo.py. The reader owns the named mutex and
    // mapping. Never use shared fields to size a GPU allocation or copy.
    struct Header {
        uint64_t session, sequence, capture_qpc;
        uint32_t width, height, format, error;
    };
    static_assert(sizeof(Header) == 40);
    static constexpr UINT capacity = 2048 * 1024 * 4;

    struct Lock {
        HANDLE handle = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE,
                                   L"Local\\AlyxStereoLock1");
        DWORD result = handle ? WaitForSingleObject(handle, 0) : WAIT_FAILED;
        bool owned = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
        ~Lock() {
            if (owned) ReleaseMutex(handle);
            if (handle) CloseHandle(handle);
        }
    };

    Header* shared_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> levels_, stage_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_;
    UINT eye_ = 0, height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    uint64_t session_ = 0;
    LONGLONG pending_ = 0, next_ = 0, frequency_ = 0;

    static LONGLONG Now() {
        LARGE_INTEGER t{};
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }

    bool Attach() {
        if (shared_) return true;
        HANDLE file = OpenFileMappingW(FILE_MAP_WRITE, FALSE, L"Local\\AlyxStereoPair1");
        if (!file) return false;
        shared_ = static_cast<Header*>(MapViewOfFile(file, FILE_MAP_WRITE,
                                                    0, 0, sizeof(Header) + capacity));
        CloseHandle(file);
        return shared_ != nullptr;
    }

    HRESULT Prepare(ID3D11Device* device, D3D11_TEXTURE2D_DESC d) {
        // Typeless 8-bit sources can be copied into typed mip chains.
        if (d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS) d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS) d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        if (d.Format == DXGI_FORMAT_B8G8R8X8_TYPELESS) d.Format = DXGI_FORMAT_B8G8R8X8_UNORM;
        if (stage_ && d.Width == 2 * eye_ && d.Height == height_ && d.Format == format_)
            return S_OK;
        if (d.Width % 2 || d.Width < 8 || d.Height < 4 ||
            uint64_t(d.Width / 8) * 2 * (d.Height / 4) * 4 > capacity)
            return E_INVALIDARG;
        if (d.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
            d.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
            d.Format != DXGI_FORMAT_B8G8R8X8_UNORM)
            return DXGI_ERROR_UNSUPPORTED;

        stage_.Reset();
        view_.Reset();
        levels_.Reset();
        eye_ = d.Width / 2;
        height_ = d.Height;
        format_ = d.Format;
        d.Width = eye_;
        d.MipLevels = 3;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        HRESULT hr = device->CreateTexture2D(&d, nullptr, &levels_);
        if (FAILED(hr)) return hr;
        hr = device->CreateShaderResourceView(levels_.Get(), nullptr, &view_);
        if (FAILED(hr)) return hr;
        d.Width = 2 * (eye_ / 4);
        d.Height = height_ / 4;
        d.MipLevels = 1;
        d.BindFlags = d.MiscFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return device->CreateTexture2D(&d, nullptr, &stage_);
    }

public:
    DirectStereo() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        frequency_ = f.QuadPart;
    }
    DirectStereo(const DirectStereo&) = delete;
    DirectStereo& operator=(const DirectStereo&) = delete;
    ~DirectStereo() { Reset(); }

    void Reset() {
        if (shared_) UnmapViewOfFile(shared_);
        shared_ = nullptr;
        pending_ = next_ = 0;
        view_.Reset();
        levels_.Reset();
        stage_.Reset();
    }

    // Queue before display correction, piggybacking on the renderer's Flush.
    void Submit(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* pair) {
        const auto now = Now();
        if (pending_ || now < next_) return;
        {
            Lock lock;
            if (!lock.handle) {
                if (shared_) Reset();
                next_ = now + frequency_ / 4;
                return;
            }
            if (!lock.owned || !Attach() || !shared_->session) return;
            session_ = shared_->session;
            D3D11_TEXTURE2D_DESC d{};
            pair->GetDesc(&d);
            const HRESULT hr = Prepare(device, d);
            shared_->error = static_cast<uint32_t>(hr);
            if (FAILED(hr)) {
                next_ = now + frequency_;
                return;
            }
        }
        // Phase-lock to 30 Hz even if the compositor isn't a multiple of 30.
        const auto period = frequency_ / 30;
        next_ = (next_ && now - next_ < period ? next_ : now) + period;
        pending_ = now;
        for (UINT i = 0; i < 2; ++i) {
            D3D11_BOX box{i * eye_, 0, 0, (i + 1) * eye_, height_, 1};
            ctx->CopySubresourceRegion(levels_.Get(), 0, 0, 0, 0, pair, 0, &box);
            ctx->GenerateMips(view_.Get());
            ctx->CopySubresourceRegion(stage_.Get(), 0, i * (eye_ / 4), 0, 0,
                                       levels_.Get(), 2, nullptr);
        }
    }

    // After the compositor sync mutex is released. Retry only on a later
    // frame. A slow reader never gets to hold up the game's next submission.
    void Poll(ID3D11DeviceContext* ctx) {
        if (!pending_) return;
        Lock lock;
        if (!lock.handle) { Reset(); return; }
        if (!lock.owned) return;
        if (shared_->session != session_) { Reset(); return; }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HRESULT hr = ctx->Map(stage_.Get(), 0, D3D11_MAP_READ,
                              D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
        if (FAILED(hr)) {
            shared_->error = static_cast<uint32_t>(hr);
            pending_ = 0;
            next_ = Now() + frequency_;
            return;
        }
        const UINT width = 2 * (eye_ / 4), height = height_ / 4;
        auto out = reinterpret_cast<unsigned char*>(shared_ + 1);
        auto in = static_cast<const unsigned char*>(mapped.pData);
        for (UINT y = 0; y < height; ++y)
            std::memcpy(out + y * width * 4, in + y * mapped.RowPitch, width * 4);
        ctx->Unmap(stage_.Get(), 0);
        shared_->width = width;
        shared_->height = height;
        shared_->format = format_;
        shared_->capture_qpc = pending_;
        ++shared_->sequence;
        pending_ = 0;
    }
};
