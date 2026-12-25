#include "platform.h"

#include <windows.h>
#include <windowsx.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <dxgi1_4.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>

using Microsoft::WRL::ComPtr;

namespace plat {

std::function<void(const std::wstring&)> onFile;
std::function<bool()> onClose;
std::function<void()> onDpi;

namespace {

constexpr UINT kWake = WM_APP + 1;

HWND g_wnd = nullptr;
std::function<void()> g_draw;
bool g_hidden = false, g_quit = false, g_inFrame = false, g_tracking = false, g_focus = true, g_sizing = false;
int g_w = 1280, g_h = 800, g_budget = 3, g_every = -1, g_captured = 0;
float g_dpi = 1;
wchar_t g_high = 0;
std::atomic<bool> g_woken = false;
bool g_work = false;  // başka bir iş parçacığı iş bıraktı
std::vector<double> g_times;

ComPtr<ID3D11Device> g_dev;
ComPtr<ID3D11DeviceContext> g_ctx;
ComPtr<IDXGISwapChain1> g_swap;
ComPtr<ID3D11Texture2D> g_target;  // penceresizken çizilen resim
ComPtr<ID3D11RenderTargetView> g_rtv;
ComPtr<ID3D11VertexShader> g_vs;
ComPtr<ID3D11PixelShader> g_ps;
ComPtr<ID3D11InputLayout> g_layout;
ComPtr<ID3D11Buffer> g_vb, g_ib, g_cb;
ComPtr<ID3D11SamplerState> g_sampler;
ComPtr<ID3D11BlendState> g_blend;
ComPtr<ID3D11RasterizerState> g_raster;
ComPtr<ID3D11DepthStencilState> g_depth;
UINT g_vbSize = 0, g_ibSize = 0;

double now() {
  static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return (double)t.QuadPart / (double)f.QuadPart;
}

// ---------------------------------------------------------------- Direct3D

const char kShader[] = R"(
cbuffer C : register(b0) { float4x4 M; };
struct V { float2 pos : POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };
struct P { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
P vs(V i) { P o; o.pos = mul(M, float4(i.pos, 0, 1)); o.col = i.col; o.uv = i.uv; return o; }
SamplerState S : register(s0);
Texture2D T : register(t0);
float4 ps(P i) : SV_Target { return i.col * T.Sample(S, i.uv); }
)";

bool makeDevice() {
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
  D3D_FEATURE_LEVEL got;
  HRESULT hr = E_FAIL;
  // Ekran kartı sürücüsü yoksa yazılımla çizilir
  if (!g_hidden) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, want, 3, D3D11_SDK_VERSION, &g_dev, &got, &g_ctx);
  if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, want, 3, D3D11_SDK_VERSION, &g_dev, &got, &g_ctx);
  if (FAILED(hr)) return false;
  ComPtr<ID3DBlob> vs, ps, err;
  if (FAILED(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vs, &err))) return false;
  if (FAILED(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, "ps", "ps_4_0", 0, 0, &ps, &err))) return false;
  if (FAILED(g_dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_vs))) return false;
  if (FAILED(g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_ps))) return false;
  const D3D11_INPUT_ELEMENT_DESC el[] = {
      {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, (UINT)offsetof(ImDrawVert, pos), D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, (UINT)offsetof(ImDrawVert, uv), D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, (UINT)offsetof(ImDrawVert, col), D3D11_INPUT_PER_VERTEX_DATA, 0},
  };
  if (FAILED(g_dev->CreateInputLayout(el, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &g_layout))) return false;
  D3D11_BUFFER_DESC cb{64, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
  if (FAILED(g_dev->CreateBuffer(&cb, nullptr, &g_cb))) return false;
  D3D11_SAMPLER_DESC sd{};
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
  g_dev->CreateSamplerState(&sd, &g_sampler);
  D3D11_BLEND_DESC bd{};
  bd.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
  g_dev->CreateBlendState(&bd, &g_blend);
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.ScissorEnable = TRUE, rd.DepthClipEnable = TRUE;
  g_dev->CreateRasterizerState(&rd, &g_raster);
  D3D11_DEPTH_STENCIL_DESC dd{};
  dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
  g_dev->CreateDepthStencilState(&dd, &g_depth);
  g_vbSize = g_ibSize = 0;
  return true;
}

bool makeTarget() {
  g_rtv.Reset(), g_target.Reset();
  if (g_hidden) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)g_w, td.Height = (UINT)g_h, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_RENDER_TARGET;
    return SUCCEEDED(g_dev->CreateTexture2D(&td, nullptr, &g_target)) && SUCCEEDED(g_dev->CreateRenderTargetView(g_target.Get(), nullptr, &g_rtv));
  }
  if (!g_swap) {
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory2> fac;
    if (FAILED(g_dev.As(&dx)) || FAILED(dx->GetAdapter(&ad)) || FAILED(ad->GetParent(IID_PPV_ARGS(&fac)))) return false;
    DXGI_SWAP_CHAIN_DESC1 sc{};
    sc.Width = (UINT)g_w, sc.Height = (UINT)g_h, sc.Format = DXGI_FORMAT_R8G8B8A8_UNORM, sc.SampleDesc.Count = 1, sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, sc.BufferCount = 2;
    sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD, sc.Scaling = DXGI_SCALING_NONE, sc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(fac->CreateSwapChainForHwnd(g_dev.Get(), g_wnd, &sc, nullptr, nullptr, &g_swap))) return false;
    fac->MakeWindowAssociation(g_wnd, DXGI_MWA_NO_ALT_ENTER);
  } else {
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (FAILED(g_swap->ResizeBuffers(0, (UINT)g_w, (UINT)g_h, DXGI_FORMAT_UNKNOWN, 0))) return false;
  }
  ComPtr<ID3D11Texture2D> back;
  return SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back))) && SUCCEEDED(g_dev->CreateRenderTargetView(back.Get(), nullptr, &g_rtv));
}

void dropTexture(ImTextureData* t) {
  if (auto* v = (ID3D11ShaderResourceView*)(intptr_t)t->TexID) v->Release();
  t->SetTexID(ImTextureID_Invalid);
  t->SetStatus(ImTextureStatus_Destroyed);
}

void updateTexture(ImTextureData* t) {
  if (t->Status == ImTextureStatus_WantCreate) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)t->Width, td.Height = (UINT)t->Height, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{t->GetPixels(), (UINT)t->GetPitch(), 0};
    ComPtr<ID3D11Texture2D> tex;
    ID3D11ShaderResourceView* v = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, &sd, &tex)) || FAILED(g_dev->CreateShaderResourceView(tex.Get(), nullptr, &v))) return;
    t->SetTexID((ImTextureID)(intptr_t)v);
    t->SetStatus(ImTextureStatus_OK);
  } else if (t->Status == ImTextureStatus_WantUpdates) {
    ComPtr<ID3D11Resource> res;
    ((ID3D11ShaderResourceView*)(intptr_t)t->TexID)->GetResource(&res);
    for (auto& r : t->Updates) {
      const D3D11_BOX b{r.x, r.y, 0, (UINT)r.x + r.w, (UINT)r.y + r.h, 1};
      g_ctx->UpdateSubresource(res.Get(), 0, &b, t->GetPixelsAt(r.x, r.y), (UINT)t->GetPitch(), 0);
    }
    t->SetStatus(ImTextureStatus_OK);
  } else if (t->Status == ImTextureStatus_WantDestroy && t->UnusedFrames > 0) {
    dropTexture(t);
  }
}

bool upload(ImDrawData* d) {
  auto grow = [&](ComPtr<ID3D11Buffer>& b, UINT& have, UINT need, UINT one, UINT bind) {
    if (b && have >= need) return true;
    have = need + need / 2 + 4096;
    b.Reset();
    const D3D11_BUFFER_DESC bd{have * one, D3D11_USAGE_DYNAMIC, bind, D3D11_CPU_ACCESS_WRITE, 0, 0};
    return SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &b));
  };
  if (!grow(g_vb, g_vbSize, (UINT)d->TotalVtxCount, sizeof(ImDrawVert), D3D11_BIND_VERTEX_BUFFER) || !grow(g_ib, g_ibSize, (UINT)d->TotalIdxCount, sizeof(ImDrawIdx), D3D11_BIND_INDEX_BUFFER)) return false;
  D3D11_MAPPED_SUBRESOURCE v, i;
  if (FAILED(g_ctx->Map(g_vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &v))) return false;
  if (FAILED(g_ctx->Map(g_ib.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &i))) return g_ctx->Unmap(g_vb.Get(), 0), false;
  auto* vp = (ImDrawVert*)v.pData;
  auto* ip = (ImDrawIdx*)i.pData;
  for (const ImDrawList* l : d->CmdLists) {
    memcpy(vp, l->VtxBuffer.Data, (size_t)l->VtxBuffer.Size * sizeof(ImDrawVert)), vp += l->VtxBuffer.Size;
    memcpy(ip, l->IdxBuffer.Data, (size_t)l->IdxBuffer.Size * sizeof(ImDrawIdx)), ip += l->IdxBuffer.Size;
  }
  g_ctx->Unmap(g_vb.Get(), 0), g_ctx->Unmap(g_ib.Get(), 0);
  D3D11_MAPPED_SUBRESOURCE c;
  if (FAILED(g_ctx->Map(g_cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &c))) return false;
  const float L = d->DisplayPos.x, R = L + d->DisplaySize.x, T = d->DisplayPos.y, B = T + d->DisplaySize.y;
  const float m[4][4] = {{2 / (R - L), 0, 0, 0}, {0, 2 / (T - B), 0, 0}, {0, 0, 0.5f, 0}, {(R + L) / (L - R), (T + B) / (B - T), 0.5f, 1}};
  memcpy(c.pData, m, sizeof m);
  g_ctx->Unmap(g_cb.Get(), 0);
  return true;
}

void render(ImDrawData* d) {
  if (d->Textures)
    for (ImTextureData* t : *d->Textures)
      if (t->Status != ImTextureStatus_OK) updateTexture(t);
  const float clear[4] = {0.1f, 0.1f, 0.1f, 1};
  g_ctx->OMSetRenderTargets(1, g_rtv.GetAddressOf(), nullptr);
  g_ctx->ClearRenderTargetView(g_rtv.Get(), clear);
  if (d->TotalVtxCount && upload(d)) {
    const D3D11_VIEWPORT vp{0, 0, d->DisplaySize.x, d->DisplaySize.y, 0, 1};
    const UINT stride = sizeof(ImDrawVert), off = 0;
    const float bf[4]{};
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->IASetInputLayout(g_layout.Get());
    g_ctx->IASetVertexBuffers(0, 1, g_vb.GetAddressOf(), &stride, &off);
    g_ctx->IASetIndexBuffer(g_ib.Get(), sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vs.Get(), nullptr, 0), g_ctx->VSSetConstantBuffers(0, 1, g_cb.GetAddressOf());
    g_ctx->PSSetShader(g_ps.Get(), nullptr, 0), g_ctx->PSSetSamplers(0, 1, g_sampler.GetAddressOf());
    g_ctx->OMSetBlendState(g_blend.Get(), bf, 0xFFFFFFFF), g_ctx->OMSetDepthStencilState(g_depth.Get(), 0), g_ctx->RSSetState(g_raster.Get());
    UINT vo = 0, io = 0;
    for (const ImDrawList* l : d->CmdLists) {
      for (const ImDrawCmd& c : l->CmdBuffer) {
        if (c.UserCallback) {
          c.UserCallback(l, &c);
          continue;
        }
        const D3D11_RECT r{(LONG)(c.ClipRect.x - d->DisplayPos.x), (LONG)(c.ClipRect.y - d->DisplayPos.y), (LONG)(c.ClipRect.z - d->DisplayPos.x), (LONG)(c.ClipRect.w - d->DisplayPos.y)};
        if (r.right <= r.left || r.bottom <= r.top) continue;
        g_ctx->RSSetScissorRects(1, &r);
        ID3D11ShaderResourceView* v = (ID3D11ShaderResourceView*)(intptr_t)c.GetTexID();
        g_ctx->PSSetShaderResources(0, 1, &v);
        g_ctx->DrawIndexed(c.ElemCount, c.IdxOffset + io, (INT)(c.VtxOffset + vo));
      }
      vo += (UINT)l->VtxBuffer.Size, io += (UINT)l->IdxBuffer.Size;
    }
  }
}

void dropDevice() {
  for (ImTextureData* t : ImGui::GetPlatformIO().Textures)
    if (t->TexID != ImTextureID_Invalid) dropTexture(t);
  g_rtv.Reset(), g_target.Reset(), g_swap.Reset(), g_vs.Reset(), g_ps.Reset(), g_layout.Reset(), g_vb.Reset(), g_ib.Reset(), g_cb.Reset(), g_sampler.Reset(), g_blend.Reset(), g_raster.Reset(), g_depth.Reset();
  if (g_ctx) g_ctx->ClearState(), g_ctx->Flush();
  g_ctx.Reset(), g_dev.Reset();
}

// ---------------------------------------------------------------- girdi

ImGuiKey keyOf(WPARAM vk, LPARAM lp) {
  const bool ext = (HIWORD(lp) & KF_EXTENDED) != 0;
  if (vk >= '0' && vk <= '9') return (ImGuiKey)(ImGuiKey_0 + (vk - '0'));
  if (vk >= 'A' && vk <= 'Z') return (ImGuiKey)(ImGuiKey_A + (vk - 'A'));
  if (vk >= VK_F1 && vk <= VK_F24) return (ImGuiKey)(ImGuiKey_F1 + (vk - VK_F1));
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return (ImGuiKey)(ImGuiKey_Keypad0 + (vk - VK_NUMPAD0));
  switch (vk) {
    case VK_TAB: return ImGuiKey_Tab;
    case VK_LEFT: return ImGuiKey_LeftArrow;
    case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow;
    case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown;
    case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End;
    case VK_INSERT: return ImGuiKey_Insert;
    case VK_DELETE: return ImGuiKey_Delete;
    case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space;
    case VK_RETURN: return ext ? ImGuiKey_KeypadEnter : ImGuiKey_Enter;
    case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_SHIFT: return MapVirtualKeyW((UINT)((lp >> 16) & 0xFF), MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? ImGuiKey_RightShift : ImGuiKey_LeftShift;
    case VK_CONTROL: return ext ? ImGuiKey_RightCtrl : ImGuiKey_LeftCtrl;
    case VK_MENU: return ext ? ImGuiKey_RightAlt : ImGuiKey_LeftAlt;
    case VK_LWIN: return ImGuiKey_LeftSuper;
    case VK_RWIN: return ImGuiKey_RightSuper;
    case VK_APPS: return ImGuiKey_Menu;
    case VK_ADD: return ImGuiKey_KeypadAdd;
    case VK_SUBTRACT: return ImGuiKey_KeypadSubtract;
    case VK_MULTIPLY: return ImGuiKey_KeypadMultiply;
    case VK_DIVIDE: return ImGuiKey_KeypadDivide;
    case VK_DECIMAL: return ImGuiKey_KeypadDecimal;
    case VK_OEM_PLUS: return ImGuiKey_Equal;
    case VK_OEM_MINUS: return ImGuiKey_Minus;
    case VK_OEM_COMMA: return ImGuiKey_Comma;
    case VK_OEM_PERIOD: return ImGuiKey_Period;
    default: return ImGuiKey_None;
  }
}

void modifiers() {
  ImGuiIO& io = ImGui::GetIO();
  auto down = [](int vk) { return (GetKeyState(vk) & 0x8000) != 0; };
  io.AddKeyEvent(ImGuiMod_Ctrl, down(VK_CONTROL));
  io.AddKeyEvent(ImGuiMod_Shift, down(VK_SHIFT));
  io.AddKeyEvent(ImGuiMod_Alt, down(VK_MENU));
}

void cursorShape() {
  LPCWSTR id = IDC_ARROW;
  switch (ImGui::GetMouseCursor()) {
    case ImGuiMouseCursor_TextInput: id = IDC_IBEAM; break;
    case ImGuiMouseCursor_ResizeAll: id = IDC_SIZEALL; break;
    case ImGuiMouseCursor_ResizeEW: id = IDC_SIZEWE; break;
    case ImGuiMouseCursor_ResizeNS: id = IDC_SIZENS; break;
    case ImGuiMouseCursor_ResizeNESW: id = IDC_SIZENESW; break;
    case ImGuiMouseCursor_ResizeNWSE: id = IDC_SIZENWSE; break;
    case ImGuiMouseCursor_Hand: id = IDC_HAND; break;
    case ImGuiMouseCursor_NotAllowed: id = IDC_NO; break;
    default: break;
  }
  SetCursor(LoadCursorW(nullptr, id));
}

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (!ImGui::GetCurrentContext()) return DefWindowProcW(w, m, wp, lp);
  ImGuiIO& io = ImGui::GetIO();
  switch (m) {
    case WM_MOUSEMOVE:
      if (!g_tracking) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t), g_tracking = true;
      }
      io.AddMousePosEvent((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
      g_budget = std::max(g_budget, 2);
      return 0;
    case WM_MOUSELEAVE:
      g_tracking = false;
      io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
      g_budget = std::max(g_budget, 2);
      return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: {
      const int b = m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK ? 0 : m == WM_RBUTTONDOWN || m == WM_RBUTTONDBLCLK ? 1 : m == WM_MBUTTONDOWN || m == WM_MBUTTONDBLCLK ? 2 : GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? 3 : 4;
      if (!g_captured) SetCapture(w);
      g_captured |= 1 << b;
      modifiers();
      io.AddMousePosEvent((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
      io.AddMouseButtonEvent(b, true);
      g_budget = 4;
      return b > 2 ? TRUE : 0;
    }
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP: {
      const int b = m == WM_LBUTTONUP ? 0 : m == WM_RBUTTONUP ? 1 : m == WM_MBUTTONUP ? 2 : GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? 3 : 4;
      g_captured &= ~(1 << b);
      if (!g_captured && GetCapture() == w) ReleaseCapture();
      io.AddMouseButtonEvent(b, false);
      g_budget = 4;
      return b > 2 ? TRUE : 0;
    }
    case WM_CAPTURECHANGED:
      if ((HWND)lp != w && g_captured) {
        for (int b = 0; b < 5; b++)
          if (g_captured & (1 << b)) io.AddMouseButtonEvent(b, false);
        g_captured = 0;
      }
      return 0;
    case WM_MOUSEWHEEL: modifiers(), io.AddMouseWheelEvent(0, (float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA), g_budget = 4; return 0;
    case WM_MOUSEHWHEEL: modifiers(), io.AddMouseWheelEvent(-(float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, 0), g_budget = 4; return 0;
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP: {
      const bool down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN;
      modifiers();
      if (const ImGuiKey k = keyOf(wp, lp); k != ImGuiKey_None) io.AddKeyEvent(k, down);
      g_budget = 4;
      if (m == WM_SYSKEYDOWN && (wp == VK_F4 || wp == VK_SPACE)) break;
      if (m == WM_SYSKEYDOWN || m == WM_SYSKEYUP) return 0;
      return 0;
    }
    case WM_SYSCHAR: return 0;  // Alt+harf: Windows'un uyarı sesi çıkmasın
    case WM_CHAR:
      if (IS_HIGH_SURROGATE(wp)) g_high = (wchar_t)wp;
      else if (IS_LOW_SURROGATE(wp) && g_high) io.AddInputCharacterUTF16(g_high), io.AddInputCharacterUTF16((ImWchar16)wp), g_high = 0;
      else if (wp >= 32) io.AddInputCharacterUTF16((ImWchar16)wp);
      g_budget = 4;
      return 0;
    case WM_SETFOCUS: case WM_KILLFOCUS:
      g_focus = m == WM_SETFOCUS;
      io.AddFocusEvent(g_focus);
      if (g_focus) modifiers();
      g_budget = 3;
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) != HTCLIENT) break;
      cursorShape();
      return TRUE;
    case WM_SIZE:
      if (wp == SIZE_MINIMIZED) return 0;
      if (LOWORD(lp) && HIWORD(lp) && (LOWORD(lp) != g_w || HIWORD(lp) != g_h)) {
        g_w = LOWORD(lp), g_h = HIWORD(lp);
        if (g_dev) makeTarget();
        g_budget = 3;
        if (g_sizing) frame();
      }
      return 0;
    case WM_ENTERSIZEMOVE: g_sizing = true, SetTimer(w, 1, 16, nullptr); return 0;
    case WM_EXITSIZEMOVE: g_sizing = false, KillTimer(w, 1); return 0;
    case WM_TIMER:
      if (wp == 1) frame();
      return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(w, nullptr), g_budget = std::max(g_budget, 2); return 0;
    case WM_GETMINMAXINFO: {
      auto* i = (MINMAXINFO*)lp;
      i->ptMinTrackSize = {(LONG)(880 * g_dpi), (LONG)(560 * g_dpi)};
      return 0;
    }
    case WM_DPICHANGED: {
      g_dpi = (float)HIWORD(wp) / 96;
      const RECT* r = (const RECT*)lp;
      SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      if (onDpi) onDpi();
      g_budget = 4;
      return 0;
    }
    case WM_DROPFILES: {
      const HDROP d = (HDROP)wp;
      wchar_t p[4096];
      if (DragQueryFileW(d, 0, p, 4096) && onFile) onFile(p);
      DragFinish(d);
      SetForegroundWindow(w);
      g_budget = 4;
      return 0;
    }
    case WM_COPYDATA: {  // programın ikinci kopyası dosya yolladı
      const auto* c = (const COPYDATASTRUCT*)lp;
      if (c->dwData == 0x4E53 && c->cbData >= 2 && onFile) onFile(std::wstring((const wchar_t*)c->lpData, c->cbData / 2));
      g_budget = 4;
      return TRUE;
    }
    case WM_CLOSE:
      if (onClose && !onClose()) return g_budget = 4, 0;
      g_quit = true;
      return 0;
    case WM_DESTROY: g_quit = true; return 0;
    case WM_ENDSESSION:
      if (wp && onClose) onClose();
      return 0;
    case kWake: g_woken = false, g_work = true, g_budget = std::max(g_budget, 2); return 0;
    default: break;
  }
  return DefWindowProcW(w, m, wp, lp);
}

void setupIo() {
  ImGuiIO& io = ImGui::GetIO();
  io.BackendPlatformName = "nester_win32", io.BackendRendererName = "nester_dx11";
  io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
  io.IniFilename = nullptr, io.LogFilename = nullptr;
  ImGuiPlatformIO& p = ImGui::GetPlatformIO();
  p.Renderer_TextureMaxWidth = p.Renderer_TextureMaxHeight = 8192;
  if (g_hidden) return;
  p.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* t) { copyText(t); };
  p.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
    static std::string s;
    s.clear();
    if (!OpenClipboard(g_wnd)) return nullptr;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
      if (const wchar_t* w = (const wchar_t*)GlobalLock(h)) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n > 1) s.resize((size_t)n - 1), WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        GlobalUnlock(h);
      }
    CloseClipboard();
    return s.c_str();
  };
}

}  // namespace

// ---------------------------------------------------------------- yaşam döngüsü

bool open(const wchar_t* title, const Placement& at, std::function<void()> draw) {
  g_draw = std::move(draw);
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();  // pencere iletileri gelmeye başlamadan hazır olmalı
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  WNDCLASSEXW wc{sizeof wc};
  wc.style = CS_DBLCLKS, wc.lpfnWndProc = proc, wc.hInstance = GetModuleHandleW(nullptr), wc.lpszClassName = L"NesterPencere";
  wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
  wc.hIconSm = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = CreateSolidBrush(RGB(26, 26, 26));
  RegisterClassExW(&wc);
  Placement p = at;
  // Kayıtlı yer artık var olmayan bir ekrandaysa baştan seçilir
  if (p.w > 0) {
    const RECT r{p.x, p.y, p.x + p.w, p.y + p.h};
    if (!MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) p.w = 0;
  }
  if (p.w <= 0) {
    POINT c;
    GetCursorPos(&c);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int W = mi.rcWork.right - mi.rcWork.left, H = mi.rcWork.bottom - mi.rcWork.top;
    p.w = W * 82 / 100, p.h = H * 86 / 100;
    p.x = mi.rcWork.left + (W - p.w) / 2, p.y = mi.rcWork.top + (H - p.h) / 2;
  }
  g_wnd = CreateWindowExW(0, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW, p.x, p.y, p.w, p.h, nullptr, nullptr, wc.hInstance, nullptr);
  if (!g_wnd) return false;
  g_dpi = (float)GetDpiForWindow(g_wnd) / 96;
  RECT r;
  GetClientRect(g_wnd, &r);
  g_w = std::max(1L, r.right), g_h = std::max(1L, r.bottom);
  if (!makeDevice() || !makeTarget()) return false;
  setupIo();
  DragAcceptFiles(g_wnd, TRUE);
  // Yönetici olarak çalışırken de normal gezginden dosya bırakılabilsin
  for (UINT m : {(UINT)WM_DROPFILES, (UINT)WM_COPYDATA, 0x0049u}) ChangeWindowMessageFilterEx(g_wnd, m, MSGFLT_ALLOW, nullptr);
  ShowWindow(g_wnd, at.maximized ? SW_SHOWMAXIMIZED : SW_SHOW);
  return true;
}

bool openHidden(int w, int h, float dpi, std::function<void()> draw) {
  g_hidden = true, g_draw = std::move(draw), g_w = w, g_h = h, g_dpi = dpi;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (!makeDevice() || !makeTarget()) return false;
  setupIo();
  return true;
}

void frame() {
  if (g_inFrame || !g_dev) return;
  g_inFrame = true;
  ImGuiIO& io = ImGui::GetIO();
  static double last = now();
  const double t = now();
  io.DeltaTime = std::clamp((float)(t - last), 0.0001f, 0.1f), last = t;
  io.DisplaySize = {(float)g_w, (float)g_h};
  g_every = -1;
  ImGui::NewFrame();
  g_draw();
  ImGui::Render();
  render(ImGui::GetDrawData());
  if (g_swap && !IsIconic(g_wnd)) {
    const HRESULT hr = g_swap->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {  // sürücü yeniden başladı
      dropDevice();
      if (!makeDevice() || !makeTarget()) g_quit = true;
      g_budget = 4;
    }
    if (GetForegroundWindow() == g_wnd) {
      static ImGuiMouseCursor shape = ImGuiMouseCursor_Arrow;
      if (const auto c = ImGui::GetMouseCursor(); c != shape && g_tracking) shape = c, cursorShape();
    }
  }
  g_times.push_back(t);
  while (!g_times.empty() && t - g_times.front() > 1) g_times.erase(g_times.begin());
  g_inFrame = false;
}

void run() {
  double last = 0;
  while (!g_quit) {
    MSG m;
    if (const bool iconic = IsIconic(g_wnd); g_budget <= 0 || iconic) {
      DWORD wait = !iconic ? 1000 : g_work ? 100 : INFINITE;
      if (g_every >= 0 && !iconic) wait = std::min(wait, (DWORD)g_every);
      if (ImGui::GetIO().WantTextInput && !iconic) wait = std::min<DWORD>(wait, 200);
      if (MsgWaitForMultipleObjectsEx(0, nullptr, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_TIMEOUT) g_budget = std::max(g_budget, 1);
    }
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
    if (g_quit) continue;
    if (IsIconic(g_wnd)) {  // görünmüyor: yalnız başka iş parçacıklarından gelen işler için, seyrek
      if (g_work && now() - last > 0.1) g_work = false, last = now(), frame();
      continue;
    }
    if (g_budget > 0) g_budget--, frame();
  }
}

void close() {
  dropDevice();
  if (g_wnd) DestroyWindow(g_wnd), g_wnd = nullptr;
  ImGui::DestroyContext();
  CoUninitialize();
}
void quit() { PostMessageW(g_wnd, WM_CLOSE, 0, 0); }

Placement placement() {
  Placement p;
  WINDOWPLACEMENT w{sizeof w};
  if (!g_wnd || !GetWindowPlacement(g_wnd, &w)) return p;
  const RECT& r = w.rcNormalPosition;
  // rcNormalPosition çalışma alanına göredir; görev çubuğu soldaysa ya da üstteyse kayar
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &mi);
  p.x = r.left + (mi.rcWork.left - mi.rcMonitor.left), p.y = r.top + (mi.rcWork.top - mi.rcMonitor.top), p.w = r.right - r.left, p.h = r.bottom - r.top;
  p.maximized = w.showCmd == SW_SHOWMAXIMIZED;
  return p;
}

float dpi() { return g_dpi; }
void setTitle(const std::wstring& t) {
  if (g_wnd) SetWindowTextW(g_wnd, t.c_str());
}
void setCaption(unsigned rgb, unsigned text, unsigned border, bool dark) {
  if (!g_wnd) return;
  auto bgr = [](unsigned c) { return (COLORREF)(((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF)); };
  const BOOL d = dark;
  const COLORREF a = bgr(rgb), b = bgr(text), c = bgr(border);
  DwmSetWindowAttribute(g_wnd, 20 /*USE_IMMERSIVE_DARK_MODE*/, &d, sizeof d);
  DwmSetWindowAttribute(g_wnd, 35 /*CAPTION_COLOR*/, &a, sizeof a);
  DwmSetWindowAttribute(g_wnd, 36 /*TEXT_COLOR*/, &b, sizeof b);
  DwmSetWindowAttribute(g_wnd, 34 /*BORDER_COLOR*/, &c, sizeof c);
}
void animate(int n) { g_budget = std::max(g_budget, n); }
void wake() {
  if (g_wnd && !g_woken.exchange(true)) PostMessageW(g_wnd, kWake, 0, 0);
}
void every(int ms) { g_every = g_every < 0 ? ms : std::min(g_every, ms); }
bool focused() { return g_focus; }
void* handle() { return g_wnd; }
float fps() { return (float)g_times.size(); }

// ---------------------------------------------------------------- resim

bool savePng(const std::wstring& path) {
  ComPtr<ID3D11Texture2D> src = g_target, copy;
  if (!src && g_swap) g_swap->GetBuffer(0, IID_PPV_ARGS(&src));
  if (!src) return false;
  D3D11_TEXTURE2D_DESC td;
  src->GetDesc(&td);
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ, td.MiscFlags = 0;
  if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &copy))) return false;
  g_ctx->CopyResource(copy.Get(), src.Get());
  D3D11_MAPPED_SUBRESOURCE m;
  if (FAILED(g_ctx->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
  std::vector<BYTE> px((size_t)td.Width * td.Height * 3);
  for (UINT y = 0; y < td.Height; y++)
    for (UINT x = 0; x < td.Width; x++) {
      const BYTE* s = (const BYTE*)m.pData + (size_t)y * m.RowPitch + (size_t)x * 4;
      BYTE* d = &px[((size_t)y * td.Width + x) * 3];
      d[0] = s[2], d[1] = s[1], d[2] = s[0];
    }
  g_ctx->Unmap(copy.Get(), 0);
  ComPtr<IWICImagingFactory> f;
  ComPtr<IWICStream> st;
  ComPtr<IWICBitmapEncoder> en;
  ComPtr<IWICBitmapFrameEncode> fr;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) || FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
  if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &en)) || FAILED(en->Initialize(st.Get(), WICBitmapEncoderNoCache)) || FAILED(en->CreateNewFrame(&fr, nullptr)) || FAILED(fr->Initialize(nullptr))) return false;
  WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
  fr->SetSize(td.Width, td.Height), fr->SetPixelFormat(&fmt);
  return SUCCEEDED(fr->WritePixels(td.Height, td.Width * 3, (UINT)px.size(), px.data())) && SUCCEEDED(fr->Commit()) && SUCCEEDED(en->Commit());
}

// ---------------------------------------------------------------- Windows pencereleri

namespace {
std::wstring itemPath(IShellItem* i) {
  PWSTR p = nullptr;
  std::wstring r;
  if (i && SUCCEEDED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) r = p;
  CoTaskMemFree(p);
  return r;
}
template <class D>
std::wstring dialog(REFCLSID cls, const wchar_t* title, const std::wstring& name, const std::vector<std::pair<std::wstring, std::wstring>>& types, DWORD opt) {
  if (g_hidden) return {};
  ComPtr<D> d;
  if (FAILED(CoCreateInstance(cls, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
  DWORD o = 0;
  d->GetOptions(&o), d->SetOptions(o | opt | FOS_FORCEFILESYSTEM);
  d->SetTitle(title);
  std::vector<COMDLG_FILTERSPEC> f;
  for (auto& t : types) f.push_back({t.first.c_str(), t.second.c_str()});
  if (!f.empty()) d->SetFileTypes((UINT)f.size(), f.data());
  if (!name.empty()) d->SetFileName(name.c_str());
  if (!types.empty() && types[0].second.starts_with(L"*.") && types[0].second.find(L';') == std::wstring::npos) d->SetDefaultExtension(types[0].second.c_str() + 2);
  ComPtr<IShellItem> r;
  if (FAILED(d->Show(g_wnd)) || FAILED(d->GetResult(&r))) return {};
  return itemPath(r.Get());
}
}  // namespace

std::wstring pickFile(const wchar_t* title, const std::vector<std::pair<std::wstring, std::wstring>>& types) { return dialog<IFileOpenDialog>(CLSID_FileOpenDialog, title, {}, types, FOS_FILEMUSTEXIST); }
std::wstring pickSave(const wchar_t* title, const std::wstring& name, const std::vector<std::pair<std::wstring, std::wstring>>& types) { return dialog<IFileSaveDialog>(CLSID_FileSaveDialog, title, name, types, FOS_OVERWRITEPROMPT); }
std::wstring pickFolder(const wchar_t* title) { return dialog<IFileOpenDialog>(CLSID_FileOpenDialog, title, {}, {}, FOS_PICKFOLDERS); }

void showInFolder(const std::wstring& path) {
  if (g_hidden) return;
  if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(path.c_str())) SHOpenFolderAndSelectItems(id, 0, nullptr, 0), ILFree(id);
}

void copyText(const std::string& s) {
  if (g_hidden) return;
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, ((size_t)n + 1) * 2);
  if (!h) return;
  auto* w = (wchar_t*)GlobalLock(h);
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w, n);
  w[n] = 0;
  GlobalUnlock(h);
  if (!OpenClipboard(g_wnd)) return (void)GlobalFree(h);
  EmptyClipboard();
  if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
  CloseClipboard();
}

Usage usage() {
  static Usage u;
  static double at = -10;
  static ULONGLONG cpu = 0;
  const double t = now();
  if (t - at < 1) return u;
  PROCESS_MEMORY_COUNTERS_EX m{sizeof m};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m)) u.ramMb = (double)m.PrivateUsage / 1048576;
  FILETIME a, b, k, us;
  if (GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &us)) {
    auto v = [](FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    static const double cores = [] { SYSTEM_INFO s; GetSystemInfo(&s); return (double)std::max(1ul, s.dwNumberOfProcessors); }();
    const ULONGLONG all = v(k) + v(us);
    if (at > 0) u.cpu = std::clamp((double)(all - cpu) / 1e7 / (t - at) / cores * 100, 0.0, 100.0);
    cpu = all;
  }
  at = t;
  return u;
}

}  // namespace plat
