#include <meridian/d3d11.hpp>
#include "meridian_shaders.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstddef>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace meridian::d3d11 {
using Microsoft::WRL::ComPtr;
namespace {
using U32 = std::uint32_t;
using Color = std::array<float,4>;
struct Constants {
    Color view, east, north, focus, differences, sun, sky, rim, light;
    Color ring, axis, dust;
    std::array<std::array<int,4>,6> origin;
    Color mix_layer;
    std::array<std::array<U32,4>,6> windows;
};
static_assert(sizeof(Constants) == 400);
static_assert(sizeof(LayerVertex)==20 && offsetof(LayerVertex,facing)==16);
static_assert(sizeof(pixels::Instance)==48 && offsetof(pixels::Instance,mip)==40);
static_assert(sizeof(pixels::MipBlend)==8 && offsetof(pixels::MipBlend,weight)==4);
// Internal nodes use first as the offset of four consecutive children and
// UINT32_MAX as a sentinel. A leaf stores texture coordinates in slot and
// reuses first for its 8-bit blend weight. The GPU format stays at 8 bytes.
struct TreeNode { U32 first = 0, slot = UINT32_MAX; };

// Each visible cell contributes its lower corner in level-22 coordinates.
// Choose a level no finer than ANY submitted leaf on this face. Even if a
// view reaches a cube edge or the application supplies a disjoint patch,
// each leaf then fits entirely in one window entry. Sparse windows back
// off until their rectangular storage is linear in the visible leaf count.
struct FaceWindow {
    U32 left=UINT32_MAX,bottom=UINT32_MAX,right{},top{},count{},level=22;
    U32 first{},width{},height{};
    void include(planet::Cell c) noexcept {
        const U32 x=c.x<<(22-c.level),y=c.y<<(22-c.level);
        left=std::min(left,x);
        bottom=std::min(bottom,y);
        right=std::max(right,x);
        top=std::max(top,y);
        level=std::min<U32>(level,c.level);
        ++count;
    }
    void build(U32 offset,bool enable) noexcept {
        first=offset;
        if (!count || !enable) {
            level=left=bottom=0;
            width=height=1;
            return;
        }
        for (;;) {
            const auto shift=22-level;
            width=(right>>shift)-(left>>shift)+1;
            height=(top>>shift)-(bottom>>shift)+1;
            if (std::uint64_t{width}*height<=2*count+16) {
                left>>=shift;
                bottom>>=shift;
                return;
            }
            --level;
        }
    }
    std::array<U32,4> packed() const noexcept {
        // At most 8192 pages. The area bound keeps both spans below 2^16
        // and the sum of all six window offsets below 2^24.
        return {left,bottom,width|(height<<16),first|(level<<24)};
    }
    U32 index(planet::Cell c) const noexcept {
        const auto shift=c.level-level;
        return first+((c.y>>shift)-bottom)*width+((c.x>>shift)-left);
    }
};

void check(HRESULT result, const char* label) {
    if (FAILED(result)) throw std::system_error(static_cast<int>(result),
        std::system_category(),label);
}
void valid(bool ok, const char* msg) {
    if (!ok) throw std::invalid_argument(msg);
}
Color color(U32 c) {
    return {static_cast<float>(c&255)/255,static_cast<float>((c>>8)&255)/255,
            static_cast<float>((c>>16)&255)/255,static_cast<float>(c>>24)/255};
}
Color vector3(planet::Vec v) {
    return {static_cast<float>(v.x),static_cast<float>(v.y),static_cast<float>(v.z),0};
}
ComPtr<ID3DBlob> compile(const char* entry, const char* profile) {
    ComPtr<ID3DBlob> code, errors;
    HRESULT hr = D3DCompile(shader_code,sizeof(shader_code)-1,"pixels.hlsl",nullptr,nullptr,
        entry,profile,D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
        0,&code,&errors);
    if (FAILED(hr) && errors)
        throw std::runtime_error(std::string(static_cast<const char*>(errors->GetBufferPointer()),
            errors->GetBufferSize()));
    check(hr,entry);
    return code;
}
void viewport_ok(planet::Viewport v) {
    valid(v.width > 0 && v.height > 0 && v.width <= 16384 && v.height <= 16384,
        "invalid D3D viewport");
}
}

struct SpriteLayer::Storage {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    planet::Viewport size{};
    ID3D11Device* device{}; // Children above keep their parent alive.
    std::uint64_t bytes{};
    Storage(ID3D11Device* gpu,planet::Viewport viewport,bool mips):size(viewport),device(gpu) {
        viewport_ok(size);
        D3D11_TEXTURE2D_DESC d{};
        d.Width=size.width;
        d.Height=size.height;
        d.MipLevels=mips?0u:1u;
        d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if (mips) d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        check(gpu->CreateTexture2D(&d,nullptr,&texture),"D3D11 sprite layer");
        check(gpu->CreateRenderTargetView(texture.Get(),nullptr,&target),"D3D11 layer target");
        check(gpu->CreateShaderResourceView(texture.Get(),nullptr,&view),"D3D11 layer view");
        texture->GetDesc(&d);
        for (U32 i=0;i<d.MipLevels;++i) {
            bytes+=4ULL*std::max(1u,d.Width>>i)*std::max(1u,d.Height>>i);
        }
    }
};
SpriteLayer::SpriteLayer() noexcept=default;
SpriteLayer::~SpriteLayer()=default;
SpriteLayer::SpriteLayer(SpriteLayer&&) noexcept=default;
SpriteLayer& SpriteLayer::operator=(SpriteLayer&&) noexcept=default;
planet::Viewport SpriteLayer::size() const noexcept {
    return storage_?storage_->size:planet::Viewport{};
}
std::uint64_t SpriteLayer::bytes() const noexcept {return storage_?storage_->bytes:0;}

void project_layer(const planet::GridProjection& projection,LayerMapping m,
                   U32 columns,U32 rows,std::vector<LayerVertex>& out) {
    valid(columns && rows && std::uint64_t{columns}*rows<=1'000'000,"invalid layer mesh size");
    out.clear();
    out.reserve(6*columns*rows);
    auto vertex=[&](U32 x,U32 y) {
        const auto u=double(x)/columns,v=double(y)/rows;
        const auto p=projection.project(m.origin+m.u*u+m.v*v);
        return LayerVertex{static_cast<float>(p.pixel.x),static_cast<float>(p.pixel.y),
            static_cast<float>(u),static_cast<float>(v),static_cast<float>(p.facing)};
    };
    for (U32 j=0;j<rows;++j) {
        auto a=vertex(0,j),c=vertex(0,j+1);
        for (U32 i=0;i<columns;++i) {
            auto b=vertex(i+1,j),d=vertex(i+1,j+1);
            out.insert(out.end(),{a,b,c,c,b,d});
            a=b; c=d;
        }
    }
}

struct Renderer::Impl {
    Config config;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11Texture2D> target, staging, pages, canvas;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> depth;
    bool all_solid = false;
    ComPtr<ID3D11ShaderResourceView> bank_view, atlas_view, page_view, tree_view;
    ComPtr<ID3D11VertexShader> vs_quad, vs_globe, vs_layer;
    ComPtr<ID3D11PixelShader> ps_quad, ps_globe, ps_cutout, ps_overlay,ps_layer,ps_cutaway;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11InputLayout> layer_layout;
    ScreenDetail live;
    SpriteLayer patch;
    ComPtr<ID3D11ShaderResourceView> canvas_view;
    U32 canvas_w{},canvas_h{};
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Buffer> uniform, stream, tree;
    ComPtr<ID3D11Query> fence;
    struct Counters {
        ComPtr<ID3D11Query> clock;
        std::array<ComPtr<ID3D11Query>,GpuTiming::max_intervals+1> points;
        std::uint64_t tag{};
        U32 used{};
        bool setup(ID3D11Device* gpu) {
            if (clock) return true;
            D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
            ComPtr<ID3D11Query> span;
            if (FAILED(gpu->CreateQuery(&desc,&span))) return false;
            desc.Query=D3D11_QUERY_TIMESTAMP;
            for (auto& q:points)
                if (FAILED(gpu->CreateQuery(&desc,q.ReleaseAndGetAddressOf()))) return false;
            clock=std::move(span);
            return true;
        }
    };
    std::array<Counters,timing_slots> timing;
    U32 oldest{},pending{};
    bool sampling=false,unsupported=false;
    Counters& current() noexcept { return timing[(oldest+pending)%timing_slots]; }
    U32 atlas_w{}, atlas_h{}, bank_count{}, stream_bytes{}, tree_bytes{};
    std::vector<TreeNode> nodes;
    std::vector<bool> initialized;
    Constants constants{};
    FrameStats counters{};

    explicit Impl(Config c) : config(c) {
        viewport_ok(c.viewport);
        valid(c.tile_slots >= 6 && c.tile_slots <= Renderer::max_tile_slots,"invalid page slot count");
        initialized.resize(c.tile_slots);
        auto driver = c.device == Device::software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
        constexpr D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        const auto flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        if (c.native_window) {
            DXGI_SWAP_CHAIN_DESC sd{};
            sd.BufferDesc.Width = c.viewport.width;
            sd.BufferDesc.Height = c.viewport.height;
            sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = 2;
            sd.OutputWindow = static_cast<HWND>(c.native_window);
            sd.Windowed = TRUE;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            check(D3D11CreateDeviceAndSwapChain(nullptr,driver,nullptr,flags,&level,1,
                D3D11_SDK_VERSION,&sd,&swap,&device,nullptr,&context),"D3D11 swapchain");
            ComPtr<IDXGIFactory> factory;
            check(swap->GetParent(IID_PPV_ARGS(&factory)),"DXGI factory");
            check(factory->MakeWindowAssociation(sd.OutputWindow,DXGI_MWA_NO_ALT_ENTER),
                  "DXGI window association");
        } else {
            check(D3D11CreateDevice(nullptr,driver,nullptr,flags,&level,1,D3D11_SDK_VERSION,
                &device,nullptr,&context),"D3D11 device");
        }
        resize(c.viewport);
        auto init_shaders = [&](const char* vertex, const char* pixel,
                ComPtr<ID3D11VertexShader>& vs, ComPtr<ID3D11PixelShader>& ps) {
            auto v = compile(vertex,"vs_5_0");
            auto p = compile(pixel,"ps_5_0");
            check(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),
                nullptr,&vs),"D3D11 vertex shader");
            check(device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),
                nullptr,&ps),"D3D11 pixel shader");
            return v;
        };
        auto vs = init_shaders("sprite_vs","sprite_ps",vs_quad,ps_quad);
        init_shaders("sphere_vs",config.surface_windows?"sphere_ps":"root_ps",vs_globe,ps_globe);
        auto layer=init_shaders("layer_vs","layer_ps",vs_layer,ps_layer);
        constexpr auto vertex=D3D11_INPUT_PER_VERTEX_DATA;
        constexpr D3D11_INPUT_ELEMENT_DESC vertex_format[]{
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,vertex,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,vertex,0},
            {"TEXCOORD",1,DXGI_FORMAT_R32_FLOAT,0,16,vertex,0}
        };
        check(device->CreateInputLayout(vertex_format,3,layer->GetBufferPointer(),
            layer->GetBufferSize(),&layer_layout),"D3D11 layer layout");
        D3D11_SAMPLER_DESC sd{};
        sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxAnisotropy=1;
        sd.MaxLOD=D3D11_FLOAT32_MAX;
        sd.ComparisonFunc=D3D11_COMPARISON_NEVER;
        check(device->CreateSamplerState(&sd,&sampler),"D3D11 trilinear sampler");
        auto cut = compile("cutout_ps","ps_5_0");
        check(device->CreatePixelShader(cut->GetBufferPointer(),cut->GetBufferSize(),
            nullptr,&ps_cutout),"D3D11 cutout shader");
        auto ui=compile("overlay_ps","ps_5_0");
        auto hole=compile("cutaway_ps","ps_5_0");
        check(device->CreatePixelShader(hole->GetBufferPointer(),hole->GetBufferSize(),
            nullptr,&ps_cutaway),"D3D11 cutaway shader");
        check(device->CreatePixelShader(ui->GetBufferPointer(),ui->GetBufferSize(),
            nullptr,&ps_overlay),"D3D11 overlay shader");
        constexpr auto rate = D3D11_INPUT_PER_INSTANCE_DATA;
        const D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"RECT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,rate,1},
            {"SOURCE",0,DXGI_FORMAT_R32G32B32A32_UINT,0,16,rate,1},
            {"BANK",0,DXGI_FORMAT_R32_UINT,0,32,rate,1},
            {"ALPHA",0,DXGI_FORMAT_R32_FLOAT,0,36,rate,1},
            {"MIPPOS",0,DXGI_FORMAT_R16G16_UINT,0,40,rate,1},
            {"MIPWEIGHT",0,DXGI_FORMAT_R32_FLOAT,0,44,rate,1}
        };
        check(device->CreateInputLayout(elements,6,vs->GetBufferPointer(),vs->GetBufferSize(),
            &layout),"D3D11 sprite layout");
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&rd,&raster),"D3D11 raster state");
        D3D11_BLEND_DESC bd{};
        auto& pass = bd.RenderTarget[0];
        pass.BlendEnable = TRUE;
        pass.SrcBlend = pass.SrcBlendAlpha = D3D11_BLEND_ONE;
        pass.DestBlend = pass.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        pass.BlendOp = pass.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        pass.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(device->CreateBlendState(&bd,&blend),"D3D11 premultiplied blending");
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(Constants);
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device->CreateBuffer(&cb,nullptr,&uniform),"D3D11 view constants");
        D3D11_TEXTURE2D_DESC d{};
        // Four independently updated 64 x 64 pages per array slice.
        d.Width = d.Height = Renderer::tile_side*2;
        d.MipLevels = 1;
        d.ArraySize = (c.tile_slots+3)/4;
        d.Format = DXGI_FORMAT_R8_UINT;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&d,nullptr,&pages),"D3D11 surface pages");
        check(device->CreateShaderResourceView(pages.Get(),nullptr,&page_view),"D3D11 page view");
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
        check(device->CreateQuery(&q,&fence),"D3D11 fence");
    }

    void resize(planet::Viewport size) {
        viewport_ok(size);
        context->OMSetRenderTargets(0,nullptr,nullptr);
        rtv.Reset();
        staging.Reset();
        depth.Reset();
        live=ScreenDetail{};
        const bool resized = target != nullptr;
        target.Reset();
        if (swap) {
            if (resized)
                check(swap->ResizeBuffers(0,size.width,size.height,DXGI_FORMAT_UNKNOWN,0),
                    "D3D11 resize");
            check(swap->GetBuffer(0,IID_PPV_ARGS(&target)),"D3D11 backbuffer");
        } else {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = size.width;
            d.Height = size.height;
            d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.BindFlags = D3D11_BIND_RENDER_TARGET;
            check(device->CreateTexture2D(&d,nullptr,&target),"D3D11 offscreen target");
        }
        check(device->CreateRenderTargetView(target.Get(),nullptr,&rtv),"D3D11 render target");
        config.viewport = size;
        constants.view[0] = static_cast<float>(size.width);
        constants.view[1] = static_cast<float>(size.height);
    }

    void ensure_depth() {
        if (depth) return;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = config.viewport.width;
        d.Height = config.viewport.height;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_D32_FLOAT;
        d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> buffer;
        check(device->CreateTexture2D(&d,nullptr,&buffer),"D3D11 sprite depth buffer");
        check(device->CreateDepthStencilView(buffer.Get(),nullptr,&depth),"D3D11 sprite depth view");
    }
    void texture(U32 w, U32 h, const void* data, DXGI_FORMAT format,
                 ComPtr<ID3D11ShaderResourceView>& view,
                 ComPtr<ID3D11Texture2D>* writable=nullptr) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = format;
        d.Usage = writable ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{data,w*(format == DXGI_FORMAT_R8_UINT ? 1u : 4u),0};
        ComPtr<ID3D11Texture2D> texture;
        check(device->CreateTexture2D(&d,&init,&texture),"D3D11 immutable texture");
        ComPtr<ID3D11ShaderResourceView> next;
        check(device->CreateShaderResourceView(texture.Get(),nullptr,&next),"D3D11 texture view");
        if (writable) *writable=std::move(texture);
        view = std::move(next);
    }
    void resources(const Constants* override_view=nullptr) {
        context->UpdateSubresource(uniform.Get(),0,nullptr,override_view?override_view:&constants,0,0);
        context->VSSetConstantBuffers(0,1,uniform.GetAddressOf());
        context->PSSetConstantBuffers(0,1,uniform.GetAddressOf());
        ID3D11ShaderResourceView* srv[]{atlas_view.Get(),bank_view.Get(),page_view.Get(),tree_view.Get()};
        context->PSSetShaderResources(0,4,srv);
        counters.uploaded_bytes += sizeof(constants);
    }
    void send(ComPtr<ID3D11Buffer>& buffer, U32& capacity, const void* data, std::size_t size,
              bool structured, bool reverse_sprites = false) {
        valid(size && size <= 128u*1024*1024,"batch too large");
        const auto bytes = static_cast<U32>(size);
        if (bytes > capacity) {
            const auto next = std::max(4096u,(bytes+4095)&~4095u);
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = next;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (structured) {
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = sizeof(TreeNode);
            } else d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            ComPtr<ID3D11Buffer> created;
            check(device->CreateBuffer(&d,nullptr,&created),"D3D11 stream buffer");
            if (structured) {
                D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
                desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                desc.Buffer.NumElements = next / sizeof(TreeNode);
                ComPtr<ID3D11ShaderResourceView> created_view;
                check(device->CreateShaderResourceView(created.Get(),&desc,&created_view),
                      "D3D11 hierarchy view");
                tree_view = std::move(created_view);
            }
            buffer = std::move(created);
            capacity = next;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"D3D11 stream map");
        if (reverse_sprites) {
            const auto* src = static_cast<const pixels::Instance*>(data);
            auto* out = static_cast<pixels::Instance*>(mapped.pData);
            const auto n = bytes/sizeof(pixels::Instance);
            for (std::size_t i = 0; i < n; ++i)
                std::memcpy(out+i,src+(n-1-i),sizeof(pixels::Instance));
        } else std::memcpy(mapped.pData,data,bytes);
        context->Unmap(buffer.Get(),0);
        counters.uploaded_bytes += bytes;
    }

    void hierarchy(std::span<const planet::TileRef> tiles) {
        std::array<FaceWindow,6> windows;
        for (auto& t : tiles) {
            const auto c = t.cell;
            valid(c.valid() && c.level <= 22 && t.slot < initialized.size() && initialized[t.slot],
                  "unavailable or invalid page");
            windows[static_cast<U32>(c.face)].include(c);
        }
        U32 entries=0;
        for (U32 i=0;i<windows.size();++i) {
            auto& view=windows[i];
            view.build(entries,config.surface_windows);
            constants.windows[i]=view.packed();
            entries+=view.width*view.height;
        }
        nodes.assign(entries,TreeNode{});
        U32 direct=0,remaining=0;
        for (auto& t:tiles) {
            const auto c=t.cell;
            const auto& view=windows[static_cast<U32>(c.face)];
            auto index=view.index(c);
            const auto steps=c.level-view.level;
            direct+=steps==0;
            remaining=std::max(remaining,steps);
            for (U32 i=steps;i;) {
                --i;
                valid(nodes[index].slot == UINT32_MAX,"overlapping page");
                if (!nodes[index].first) {
                    nodes[index].first = static_cast<U32>(nodes.size());
                    nodes.resize(nodes.size()+4);
                }
                index = nodes[index].first + ((c.x>>i)&1) + 2*((c.y>>i)&1);
            }
            valid(!nodes[index].first && nodes[index].slot == UINT32_MAX,"duplicate page");
            valid(t.parent_weight>=0 && t.parent_weight<=1,"invalid terrain weight");
            auto packed=t.slot;
            if (t.inherited) {
                valid(c.level && t.parent_weight==0,"invalid inherited quadrant");
                packed|=1u<<30;
            } else if (t.parent_weight>0) {
                valid(c.level && t.parent_slot<initialized.size() && initialized[t.parent_slot] &&
                      t.parent_slot!=t.slot,"invalid transition parent");
                const auto weight=static_cast<U32>(t.parent_weight*255.+.5);
                packed|=t.parent_slot<<13;
                nodes[index].first=weight;
            }
            nodes[index].slot=packed;
        }
        send(tree,tree_bytes,nodes.data(),nodes.size()*sizeof(TreeNode),true);
        counters.surface_nodes+=static_cast<U32>(nodes.size());
        counters.direct_pages+=direct;
        counters.max_tree_steps=std::max(counters.max_tree_steps,remaining);
    }
};

Renderer::Renderer(Config c) : impl_(std::make_unique<Impl>(c)) {}
Renderer::~Renderer() = default;
Renderer::Renderer(Renderer&&) noexcept = default;
Renderer& Renderer::operator=(Renderer&&) noexcept = default;

std::string Renderer::adapter() const {
    ComPtr<IDXGIDevice> dxgi;
    check(impl_->device.As(&dxgi),"DXGI device");
    ComPtr<IDXGIAdapter> adapter;
    check(dxgi->GetAdapter(&adapter),"DXGI adapter");
    DXGI_ADAPTER_DESC description{};
    check(adapter->GetDesc(&description),"DXGI adapter description");
    std::array<char,512> name{};
    WideCharToMultiByte(CP_UTF8,0,description.Description,-1,name.data(),
        static_cast<int>(name.size()),nullptr,nullptr);
    return name.data();
}
void Renderer::resize(planet::Viewport v) { impl_->resize(v); }
void Renderer::palettes(std::span<const pixels::Palette> banks) {
    valid(!banks.empty() && banks.size() <= 16384,"invalid palette count");
    auto& p = *impl_;
    p.texture(16,static_cast<U32>(banks.size()),banks.data(),DXGI_FORMAT_R8G8B8A8_UNORM,p.bank_view);
    p.bank_count = static_cast<U32>(banks.size());
    p.all_solid = true;
    for (const auto& bank : banks)
        for (auto color : bank) if ((color >> 24) != 255) p.all_solid = false;
}
void Renderer::atlas(U32 w, U32 h, std::span<const std::uint8_t> texels) {
    valid(w && h && w <= 16384 && h <= 16384 && texels.size() == w*h,"invalid atlas dimensions");
    valid(std::all_of(texels.begin(),texels.end(),[](auto i) { return i < 16 || i == pixels::clear; }),
          "invalid atlas color");
    auto& p = *impl_;
    p.texture(w,h,texels.data(),DXGI_FORMAT_R8_UINT,p.atlas_view);
    p.atlas_w = w; p.atlas_h = h;
}
void Renderer::upload(U32 slot, std::span<const std::uint8_t> texels) {
    auto& p = *impl_;
    valid(slot < p.config.tile_slots && texels.size() == tile_side*tile_side,"invalid tile");
    valid(*std::max_element(texels.begin(),texels.end()) < 16,"invalid terrain index");
    const auto x=(slot&1u)*tile_side,y=((slot>>1)&1u)*tile_side;
    const D3D11_BOX box{x,y,0,x+tile_side,y+tile_side,1};
    p.context->UpdateSubresource(p.pages.Get(),slot>>2,&box,texels.data(),tile_side,0);
    p.initialized[slot] = true;
    p.counters.uploaded_bytes += texels.size();
}
void Renderer::begin(U32 clear_color) {
    auto& p = *impl_;
    p.counters = {};
    p.context->OMSetRenderTargets(1,p.rtv.GetAddressOf(),nullptr);
    p.context->ClearRenderTargetView(p.rtv.Get(),color(clear_color).data());
    D3D11_VIEWPORT v{0,0,p.constants.view[0],p.constants.view[1],0,1};
    p.context->RSSetViewports(1,&v);
    p.context->RSSetState(p.raster.Get());
    p.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
void Renderer::surface(const planet::Camera& camera, std::span<const planet::TileRef> leaves,
                       Lighting lighting) {
    auto& p = *impl_;
    valid(camera.viewport().width == p.config.viewport.width &&
          camera.viewport().height == p.config.viewport.height && !leaves.empty() &&
          leaves.size() <= p.config.tile_slots,"invalid surface view");
    valid(lighting.palette < p.bank_count && lighting.shading >= 0 && lighting.shading <= 1 &&
          lighting.atmosphere >= 0 && lighting.atmosphere <= 1,"invalid lighting");
    const auto& ring=lighting.ring;
    valid(ring.opacity>=0 && ring.opacity<=1 && ring.shadow>=0 && ring.shadow<=1 &&
        ring.inner>1 && ring.outer>ring.inner && std::isfinite(ring.outer),"invalid ring");
    p.hierarchy(leaves);
    auto& c = p.constants;
    c.view[2] = static_cast<float>(camera.radius()*camera.pixels_per_metre());
    c.view[3] = static_cast<float>(camera.compression());
    const auto& f = camera.frame();
    c.east = vector3(f.right());
    c.north = vector3(f.up());
    c.focus = vector3(f.center());
    const auto [x,y,z] = f.center();
    c.differences = vector3({std::abs(x)-std::abs(y),std::abs(x)-std::abs(z),
                             std::abs(y)-std::abs(z)});
    c.sun = vector3(planet::unit(lighting.sun));
    c.sky = color(lighting.sky);
    c.rim = color(lighting.rim);
    c.ring={ring.inner,ring.outer,ring.opacity,ring.shadow};
    c.axis=vector3(planet::unit(ring.normal));
    c.dust=color(ring.tint);
    c.light = {lighting.shading,lighting.atmosphere,static_cast<float>(lighting.palette),0};
    for (unsigned i = 0; i < 6; ++i) {
        auto a = axes(static_cast<planet::Face>(i));
        auto depth = dot(f.center(),a.normal);
        c.origin[i] = {};
        if (depth < .45) continue;
        auto project = [&](planet::Vec axis) {
            return static_cast<int>(std::lround((dot(f.center(),axis)/depth+1.)*134217728.));
        };
        c.origin[i] = {project(a.x),project(a.y),1,0};
    }
    p.resources();
    p.context->OMSetBlendState(nullptr,nullptr,UINT32_MAX);
    p.context->IASetInputLayout(nullptr);
    p.context->VSSetShader(p.vs_globe.Get(),nullptr,0);
    p.context->PSSetShader(p.ps_globe.Get(),nullptr,0);
    p.context->Draw(3,0);
    ++p.counters.draw_calls;
    p.counters.terrain_pages += static_cast<U32>(leaves.size());
}
void Renderer::canvas(U32 width,U32 height,std::span<const U32> rgba) {
    valid(width && height && width<=16384 && height<=16384 && rgba.size()==width*height,
        "invalid canvas dimensions");
    auto& p=*impl_;
    if (p.canvas_w==width && p.canvas_h==height) {
        update_canvas({0,0,width,height},rgba);
        return;
    }
    p.texture(width,height,rgba.data(),DXGI_FORMAT_R8G8B8A8_UNORM,p.canvas_view,&p.canvas);
    p.canvas_w=width;
    p.canvas_h=height;
    p.counters.uploaded_bytes+=rgba.size_bytes();
}
void Renderer::update_canvas(pixels::Rect r,std::span<const U32> rgba) {
    auto& p=*impl_;
    valid(r.width && r.height && r.x<p.canvas_w && r.y<p.canvas_h &&
          r.width<=p.canvas_w-r.x && r.height<=p.canvas_h-r.y && rgba.size()==r.width*r.height,
          "invalid canvas update");
    D3D11_BOX target{r.x,r.y,0,r.x+r.width,r.y+r.height,1};
    p.context->UpdateSubresource(p.canvas.Get(),0,&target,rgba.data(),4*r.width,0);
    p.counters.uploaded_bytes+=rgba.size_bytes();
}
void Renderer::sprites(std::span<const pixels::Instance> instances) { quads(instances,false); }
void Renderer::cutaway(const pixels::CutawayPass& pass) {
    valid(pass.mask.valid() && pass.first<=pass.instances.size(),"invalid sprite cutaway");
    if (pass.first==pass.instances.size() || pass.mask.minimum==1.f) sprites(pass.instances);
    else quads(pass.instances,false,false,&pass);
}
void Renderer::overlay(std::span<const pixels::Instance> instances) { quads(instances,true); }
void Renderer::quads(std::span<const pixels::Instance> instances,bool ui,bool recording,
                     const pixels::CutawayPass* pass) {
    auto& p = *impl_;
    if (instances.empty()) return;
    const auto width=ui?p.canvas_w:p.atlas_w;
    const auto height=ui?p.canvas_h:p.atlas_h;
    const auto banks=ui?1u:p.bank_count;
    bool cutout = !ui && !recording && !pass && p.all_solid && instances.size() >= 4096;
    double area = 0;
    for (const auto& s : instances) {
        const auto r = s.texels;
        valid(s.palette < banks && r.x < width && r.y < height &&
            r.width && r.height && r.width <= width-r.x && r.height <= height-r.y &&
            std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.width) &&
            std::isfinite(s.height) && s.width > 0 && s.height > 0 &&
            s.opacity >= 0 && s.opacity <= 1,"invalid sprite instance");
        if (s.opacity != 1 || s.width < static_cast<float>(r.width) ||
                s.height < static_cast<float>(r.height)) cutout = false;
        if (s.mip.weight!=0.f) {
            valid(!ui && s.mip.weight>0 && s.mip.weight<=1 &&
                s.mip.x<width && s.mip.y<height &&
                (r.width+1)/2<=width-s.mip.x && (r.height+1)/2<=height-s.mip.y,
                "invalid sprite mip transition");
            cutout=false;
        }
        area += static_cast<double>(s.width)*s.height;
    }
    cutout = cutout && area > 3.*p.config.viewport.width*p.config.viewport.height;
    p.send(p.stream,p.stream_bytes,instances.data(),instances.size_bytes(),false,cutout);
    if (pass) {
        // Sprite shaders use neither geographic axis. Borrow two view
        // registers locally, leaving the next surface draw untouched.
        auto values=p.constants;
        const auto& a=pass->mask;
        const float start=a.inner*a.inner;
        values.east={a.x,a.y,a.cell,1.f/a.cell};
        values.north={start,1.f/(a.outer*a.outer-start),a.minimum,0};
        p.resources(&values);
    } else p.resources();
    if (cutout) {
        p.ensure_depth();
        p.context->ClearDepthStencilView(p.depth.Get(),D3D11_CLEAR_DEPTH,1,0);
        p.context->OMSetRenderTargets(1,p.rtv.GetAddressOf(),p.depth.Get());
    }
    p.context->OMSetBlendState(cutout ? nullptr : p.blend.Get(),nullptr,UINT32_MAX);
    p.context->IASetInputLayout(p.layout.Get());
    const U32 stride = sizeof(pixels::Instance), offset = 0;
    p.context->IASetVertexBuffers(0,1,p.stream.GetAddressOf(),&stride,&offset);
    p.context->VSSetShader(p.vs_quad.Get(),nullptr,0);
    if (ui) p.context->PSSetShaderResources(4,1,p.canvas_view.GetAddressOf());
    const auto count=static_cast<U32>(instances.size());
    const auto split=pass?pass->first:count;
    if (split) {
        p.context->PSSetShader(ui ? p.ps_overlay.Get() : cutout ? p.ps_cutout.Get() : p.ps_quad.Get(),nullptr,0);
        p.context->DrawInstanced(6,split,0,0);
        ++p.counters.draw_calls;
    }
    if (split<count) {
        p.context->PSSetShader(p.ps_cutaway.Get(),nullptr,0);
        p.context->DrawInstanced(6,count-split,0,split);
        ++p.counters.draw_calls;
    }
    if (ui) {
        ID3D11ShaderResourceView* none=nullptr;
        p.context->PSSetShaderResources(4,1,&none);
    }
    if (cutout) p.context->OMSetRenderTargets(1,p.rtv.GetAddressOf(),nullptr);
    p.counters.instances += static_cast<U32>(instances.size());
}
void Renderer::record(SpriteLayer& dst,planet::Viewport size,pixels::Rect area,
                      std::span<const pixels::Instance> items) {
    auto& p=*impl_;
    auto& target=dst.storage_->target;
    const auto w=static_cast<float>(size.width),h=static_cast<float>(size.height);
    const D3D11_VIEWPORT port{-static_cast<float>(area.x),-static_cast<float>(area.y),w,h,0,1};
    const auto main_view=p.constants.view;
    const auto prior_layer=p.constants.mix_layer;
    auto restore=[&] {
        p.constants.view=main_view;
        p.constants.mix_layer=prior_layer;
        p.context->OMSetRenderTargets(1,p.rtv.GetAddressOf(),nullptr);
        D3D11_VIEWPORT old{0,0,main_view[0],main_view[1],0,1};
        p.context->RSSetViewports(1,&old);
    };
    p.constants.view[0]=w;
    p.constants.view[1]=h;
    p.constants.mix_layer={0,0,static_cast<float>(area.x),static_cast<float>(area.y)};
    p.context->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
    p.context->ClearRenderTargetView(target.Get(),Color{}.data());
    p.context->RSSetViewports(1,&port);
    p.context->RSSetState(p.raster.Get());
    p.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    try {
        quads(items,false,true);
    } catch (...) {
        restore();
        throw;
    }
    restore();
}
SpriteLayer Renderer::bake(planet::Viewport size,std::span<const pixels::Instance> items) {
    auto& p=*impl_;
    SpriteLayer result;
    result.storage_=std::make_unique<SpriteLayer::Storage>(p.device.Get(),size,true);
    record(result,size,{0,0,size.width,size.height},items);
    p.context->GenerateMips(result.storage_->view.Get());
    p.counters.cached_pixels+=std::uint64_t{size.width}*size.height;
    return result;
}
void Renderer::redraw(SpriteLayer& layer,pixels::Rect r,std::span<const pixels::Instance> items) {
    auto& p=*impl_;
    const auto size=layer.size();
    valid(layer.storage_ && layer.storage_->device==p.device.Get() && r.width && r.height &&
        r.x<size.width && r.y<size.height && r.width<=size.width-r.x && r.height<=size.height-r.y,
        "invalid layer update");
    // A temporary target makes the clear local and leaves the layer usable
    // if validation or allocation fails. Align small targets for reuse.
    const planet::Viewport aligned{(r.width+63u)&~63u,(r.height+63u)&~63u};
    SpriteLayer large;
    auto& dst=aligned.width<=1024 && aligned.height<=1024?p.patch:large;
    if (dst.size().width<aligned.width || dst.size().height<aligned.height) {
        const planet::Viewport next{std::max(dst.size().width,aligned.width),
                                    std::max(dst.size().height,aligned.height)};
        dst.storage_=std::make_unique<SpriteLayer::Storage>(p.device.Get(),next,false);
    }
    record(dst,size,r,items);
    const D3D11_BOX box{0,0,0,r.width,r.height,1};
    p.context->CopySubresourceRegion(layer.storage_->texture.Get(),0,r.x,r.y,0,
        dst.storage_->texture.Get(),0,&box);
    p.context->GenerateMips(layer.storage_->view.Get());
    p.counters.cached_pixels+=std::uint64_t{r.width}*r.height;
}
void Renderer::composite(const SpriteLayer& src,std::span<const LayerVertex> mesh,
                         float opacity,float detail,std::span<const pixels::Instance> items) {
    mix(src,mesh,opacity,detail,items,nullptr);
}
void Renderer::resolve_detail(ScreenDetail& out,std::span<const pixels::Instance> items) {
    auto& p=*impl_;
    const auto size=p.config.viewport;
    auto& target=out.image_;
    // Clear happens before instance validation. An error must never make
    // the partially recorded image look like a reusable previous version.
    try {
        if (!target.storage_ || target.storage_->device!=p.device.Get() ||
                target.size().width!=size.width || target.size().height!=size.height)
            target.storage_=std::make_unique<SpriteLayer::Storage>(p.device.Get(),size,false);
        record(target,size,{0,0,size.width,size.height},items);
    } catch (...) {
        target=SpriteLayer{};
        throw;
    }
}
void Renderer::composite_resolved(const SpriteLayer& src,std::span<const LayerVertex> mesh,
                                  float opacity,float detail,const ScreenDetail& resolved) {
    const auto& image=resolved.image_;
    const auto size=impl_->config.viewport;
    valid(image.storage_ && image.storage_->device==impl_->device.Get() &&
          image.size().width==size.width && image.size().height==size.height,
          "invalid screen detail");
    mix(src,mesh,opacity,detail,{},&resolved);
}
void Renderer::mix(const SpriteLayer& src,std::span<const LayerVertex> mesh,
                   float opacity,float detail,std::span<const pixels::Instance> items,
                   const ScreenDetail* resolved) {
    auto& p=*impl_;
    valid(src.storage_ && src.storage_->device==p.device.Get() && mesh.size()%3==0 &&
        opacity>=0 && opacity<=1 && detail>=0 && detail<=1,"invalid layer draw");
    if (mesh.empty() || opacity==0) return;
    for (auto& v:mesh) {
        valid(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.u) &&
            std::isfinite(v.v) && std::isfinite(v.facing),"invalid layer vertex");
    }
    if (detail>0 && !resolved) {
        resolve_detail(p.live,items);
        resolved=&p.live;
    }
    p.send(p.stream,p.stream_bytes,mesh.data(),mesh.size_bytes(),false);
    p.constants.mix_layer={opacity,detail,0,0};
    p.resources();
    ID3D11ShaderResourceView* images[]{src.storage_->view.Get(),
        detail>0?resolved->image_.storage_->view.Get():nullptr};
    p.context->PSSetShaderResources(5,2,images);
    p.context->PSSetSamplers(0,1,p.sampler.GetAddressOf());
    p.context->OMSetBlendState(p.blend.Get(),nullptr,UINT32_MAX);
    p.context->IASetInputLayout(p.layer_layout.Get());
    const U32 stride=sizeof(LayerVertex),offset=0;
    p.context->IASetVertexBuffers(0,1,p.stream.GetAddressOf(),&stride,&offset);
    p.context->VSSetShader(p.vs_layer.Get(),nullptr,0);
    p.context->PSSetShader(p.ps_layer.Get(),nullptr,0);
    p.context->Draw(static_cast<U32>(mesh.size()),0);
    ID3D11ShaderResourceView* none[2]{};
    p.context->PSSetShaderResources(5,2,none);
    ++p.counters.draw_calls;
    ++p.counters.composites;
}
void Renderer::present(bool sync) {
    if (impl_->swap) check(impl_->swap->Present(sync ? 1 : 0,0),"D3D11 present");
}
bool Renderer::begin_timing(std::uint64_t tag) {
    auto& p=*impl_;
    if (p.sampling || p.pending==timing_slots || p.unsupported) return false;
    auto& s=p.current();
    if (!s.setup(p.device.Get())) {
        p.unsupported=true;
        return false;
    }
    s.tag=tag;
    s.used=1;
    p.context->Begin(s.clock.Get());
    p.context->End(s.points[0].Get());
    p.sampling=true;
    return true;
}
bool Renderer::mark_timing() noexcept {
    auto& p=*impl_;
    if (!p.sampling) return false;
    auto& s=p.current();
    if (s.used==GpuTiming::max_intervals) return false;
    p.context->End(s.points[s.used++].Get());
    return true;
}
bool Renderer::end_timing() noexcept {
    auto& p=*impl_;
    if (!p.sampling) return false;
    auto& s=p.current();
    p.context->End(s.points[s.used++].Get());
    p.context->End(s.clock.Get());
    p.sampling=false;
    ++p.pending;
    return true;
}
std::optional<GpuTiming> Renderer::poll_timing() {
    auto& p=*impl_;
    if (!p.pending) return std::nullopt;
    auto& s=p.timing[p.oldest];
    auto ready=[&](auto& query,auto& data) {
        const auto hr=p.context->GetData(query.Get(),&data,static_cast<UINT>(sizeof(data)),
            D3D11_ASYNC_GETDATA_DONOTFLUSH);
        check(hr,"D3D11 timing");
        return hr==S_OK;
    };
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    if (!ready(s.clock,clock)) return std::nullopt;
    GpuTiming result{s.tag,s.used-1,!clock.Disjoint && clock.Frequency>0,{}};
    if (result.valid) {
        UINT64 last{};
        if (!ready(s.points[0],last)) return std::nullopt;
        for (U32 i=1;i<s.used;++i) {
            UINT64 next{};
            if (!ready(s.points[i],next)) return std::nullopt;
            if (next<last) { result.valid=false; result.milliseconds={}; break; }
            result.milliseconds[i-1]=static_cast<double>(next-last)*1000./static_cast<double>(clock.Frequency);
            last=next;
        }
    }
    --p.pending;
    p.oldest=(p.oldest+1)%timing_slots;
    return result;
}
void Renderer::wait() {
    auto& p = *impl_;
    p.context->End(p.fence.Get());
    p.context->Flush();
    for (;;) {
        const auto hr = p.context->GetData(p.fence.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_OK) break;
        check(hr,"D3D11 wait");
        std::this_thread::yield();
    }
}
std::vector<U32> Renderer::readback() {
    auto& p = *impl_;
    auto [w,h] = p.config.viewport;
    if (!p.staging) {
        D3D11_TEXTURE2D_DESC d{};
        p.target->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.BindFlags = d.MiscFlags = 0;
        check(p.device->CreateTexture2D(&d,nullptr,&p.staging),"D3D11 readback target");
    }
    std::vector<U32> rgba(w*h);
    p.context->CopyResource(p.staging.Get(),p.target.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    check(p.context->Map(p.staging.Get(),0,D3D11_MAP_READ,0,&m),"D3D11 readback map");
    for (U32 y = 0; y < h; ++y)
        std::memcpy(rgba.data()+y*w,static_cast<const char*>(m.pData)+y*m.RowPitch,w*4);
    p.context->Unmap(p.staging.Get(),0);
    return rgba;
}
FrameStats Renderer::stats() const noexcept { return impl_->counters; }
} // namespace meridian::d3d11
