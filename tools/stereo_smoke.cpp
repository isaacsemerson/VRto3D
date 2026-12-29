// SPDX-License-Identifier: LGPL-3.0-or-later
// Feed the real exporter a tiny red/blue pair using software Direct3D.
#include "../vrto3d/src/direct_stereo.h"

int main() {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr,
                                 0, D3D11_SDK_VERSION, &device, nullptr, &ctx)))
        return 1;
    uint32_t pixels[8][24]{};
    for (auto& row : pixels)
        for (int x = 0; x < 24; ++x)
            row[x] = x < 12 ? 0xff0000ff : 0xffff0000;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = 24;
    d.Height = 8;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels, sizeof(pixels[0]), 0};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pair;
    if (FAILED(device->CreateTexture2D(&d, &data, &pair))) return 2;
    DirectStereo exporter;
    for (int i = 0; i < 100; ++i) {
        exporter.Submit(device.Get(), ctx.Get(), pair.Get());
        ctx->Flush();
        exporter.Poll(ctx.Get());
        Sleep(10);
    }
    return 0;
}
