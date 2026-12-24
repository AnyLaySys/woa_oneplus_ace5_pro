#pragma once
struct MpoCaps { UINT planes; bool scale; };
static bool mpo_format(DXGI_FORMAT f,UINT planes) {
 return planes>1 && (f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM ||
   f==DXGI_FORMAT_R10G10B10A2_UNORM || f==DXGI_FORMAT_R16G16B16A16_FLOAT);
}
