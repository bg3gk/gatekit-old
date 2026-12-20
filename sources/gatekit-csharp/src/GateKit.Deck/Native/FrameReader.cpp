// Standalone reader for GateKit FrameShare v1. Only opens its public shared
// section and texture. No access to the game window or its address space.
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
struct Header {
    uint32_t magic, version, enabled, width, height, format, hdr10, generation, reserved0, reserved1;
    uint64_t frame, presents, frameQpc, frequency, adapterLuid, copyTicks, copyCount, skipped;
    wchar_t textureName[64];
};
static_assert(offsetof(Header, frame)==40 && offsetof(Header, textureName)==104);
static void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) { char reason[160]; std::snprintf(reason,sizeof(reason),"%s: HRESULT 0x%08lx",operation,(unsigned long)hr);
        throw std::runtime_error(reason); }
}
struct Share {
    HANDLE mapping{};
    const Header* view{};
    Share(unsigned pid) {
        auto name=L"Local\\GateKitFrameShare_"+std::to_wstring(pid);
        mapping=OpenFileMappingW(FILE_MAP_READ,FALSE,name.c_str());
        if(!mapping) throw std::runtime_error("GateKit frame mirror section is unavailable");
        view=static_cast<const Header*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,sizeof(Header)));
        if(!view) {CloseHandle(mapping);throw std::runtime_error("Cannot map public mirror header");}
    }
    Header read() const { Header out; MemoryBarrier(); std::memcpy(&out,view,sizeof(out)); MemoryBarrier();return out; }
    ~Share(){ if(view) UnmapViewOfFile(view); if(mapping) CloseHandle(mapping); }
};
struct TimerPeriod {TimerPeriod(){timeBeginPeriod(1);} ~TimerPeriod(){timeEndPeriod(1);} };
static uint64_t clockNow(){LARGE_INTEGER tick;QueryPerformanceCounter(&tick);return tick.QuadPart;}
static void record(unsigned pid, double seconds, const fs::path& dir) {
    Share share(pid);
    auto start=share.read();
    if(start.magic!=0x53464B47 || start.version!=1 || !start.enabled || !start.width || !start.frequency)
        throw std::runtime_error("Unsupported or inactive GateKit mirror");
    if(start.format!=24 && start.format!=28 && start.format!=29 && start.format!=87 && start.format!=91)
        throw std::runtime_error("Unsupported 32-bit DXGI capture format");
    ComPtr<IDXGIFactory1> factory;check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"DXGI factory");
    ComPtr<IDXGIAdapter1> adapter;
    for(UINT index=0;;++index){
        HRESULT hr=factory->EnumAdapters1(index,&adapter);
        if(hr==DXGI_ERROR_NOT_FOUND)throw std::runtime_error("Game GPU adapter not found");
        check(hr,"EnumAdapters1");
        DXGI_ADAPTER_DESC1 desc{};check(adapter->GetDesc1(&desc),"GetDesc1");
        uint64_t luid;std::memcpy(&luid,&desc.AdapterLuid,sizeof(luid));if(luid==start.adapterLuid)break;
        adapter.Reset();
    }
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context),"D3D11 device");
    ComPtr<ID3D11Device1> device1;check(device.As(&device1),"D3D11.1");
    ComPtr<ID3D11Texture2D> texture;
    check(device1->OpenSharedResourceByName(start.textureName,DXGI_SHARED_RESOURCE_READ,IID_PPV_ARGS(&texture)),"OpenSharedResourceByName");
    ComPtr<IDXGIKeyedMutex> mutex;check(texture.As(&mutex),"keyed mutex");
    D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
    if(desc.Width!=start.width||desc.Height!=start.height||desc.Format!=start.format)throw std::runtime_error("Texture changed when opening");
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.MiscFlags=0;
    ComPtr<ID3D11Texture2D> staging;check(device->CreateTexture2D(&desc,nullptr,&staging),"create staging texture");
    std::ofstream raw(dir/"pixels.raw",std::ios::binary), csv(dir/"frames.csv"), info(dir/"mirror.csv");
    if(!raw||!csv||!info)throw std::runtime_error("Cannot create capture output");
    info<<"width,height,format,hdr10,qpcFrequency,generation,pid\n"<<desc.Width<<','<<desc.Height<<','<<start.format<<','<<start.hdr10<<','<<start.frequency<<','<<start.generation<<','<<pid<<'\n';info.close();
    csv<<"index,mirrorFrame,presents,frameQpc,sourceSkipped,readerQpc\n";
    TimerPeriod timer;
    const size_t pitch=desc.Width*4;
    uint64_t last=start.frame, count=0;
    const uint64_t deadline=clockNow()+static_cast<uint64_t>(seconds*start.frequency);
    while(clockNow()<deadline) {
        auto h=share.read();
        if(h.generation!=start.generation||!h.enabled||h.hdr10!=start.hdr10)throw std::runtime_error("Mirror resized, disconnected or changed HDR mode; repeat at a fixed resolution");
        if(h.frame==last){Sleep(1);continue;}
        auto locked=mutex->AcquireSync(0,0);
        if(locked==WAIT_TIMEOUT){Sleep(1);continue;}
        if(locked!=S_OK)throw std::runtime_error("Lost shared texture mutex");
        auto before=share.read();
        context->CopyResource(staging.Get(),texture.Get());
        auto after=share.read();
        check(mutex->ReleaseSync(0),"release mirror");
        // Writer updates bookkeeping immediately after releasing its own lock.
        // Discard an ambiguous sample at a publication or resize boundary.
        if(before.frame!=after.frame || before.frameQpc!=after.frameQpc || before.presents!=after.presents ||
           after.generation!=start.generation || after.frame==last)continue;
        D3D11_MAPPED_SUBRESOURCE data{};check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&data),"read private GPU copy");
        auto stamp=clockNow();
        if(data.RowPitch==pitch)raw.write(static_cast<const char*>(data.pData),pitch*desc.Height);
        else for(UINT row=0;row<desc.Height;++row)raw.write(static_cast<const char*>(data.pData)+row*data.RowPitch,pitch);
        context->Unmap(staging.Get(),0);
        csv<<count<<','<<after.frame<<','<<after.presents<<','<<after.frameQpc<<','<<after.skipped<<','<<stamp<<'\n';
        if(!raw||!csv)throw std::runtime_error("Writing captured frame failed; check free disk space");
        if(count==0){csv.flush();std::ofstream(dir/"recording.ready")<<after.frameQpc;}
        last=after.frame;++count;
    }
    raw.close();csv.close();
    if(!raw||!csv||count<2)throw std::runtime_error("Insufficient complete frames");
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=4){std::fprintf(stderr,"Usage: mirror-reader PID SECONDS EXISTING_DIRECTORY\n");return 2;}
    try{record(std::stoul(argv[1]),std::stod(argv[2]),fs::path(argv[3]));return 0;}
    catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
