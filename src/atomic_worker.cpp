#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <cwchar>

using Microsoft::WRL::ComPtr;

namespace {
void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        std::fprintf(stderr, "%s failed: 0x%08lx\n", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(what);
    }
}
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
struct Gpu {
    ComPtr<IDXGIFactory6> factory;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> local;
    UINT64 serial = 0;
    Handle event;
    explicit Gpu(const wchar_t* name) {
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "factory");
        for (UINT i=0;;++i) {
            ComPtr<IDXGIAdapter1> adapter;
            HRESULT hr=factory->EnumAdapters1(i,&adapter);
            if(hr==DXGI_ERROR_NOT_FOUND) break;
            check(hr,"adapter enumeration");
            DXGI_ADAPTER_DESC1 desc{};
            check(adapter->GetDesc1(&desc),"adapter description");
            if (desc.VendorId==0x10de && std::wstring(desc.Description).find(name)!=std::wstring::npos) {
                check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)), "device");
                std::wprintf(L"GPU: %ls\n",desc.Description);
                break;
            }
        }
        if (!device) throw std::runtime_error("GPU not found");
        D3D12_COMMAND_QUEUE_DESC q{};
        check(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)),"queue");
        check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&alloc)),"allocator");
        check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc.Get(),nullptr,IID_PPV_ARGS(&list)),"list");
        check(list->Close(),"close initial list");
        check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&local)),"local fence");
        event.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if (!event.value) throw std::runtime_error("event");
    }
    void begin() {
        check(alloc->Reset(),"reset allocator");
        check(list->Reset(alloc.Get(),nullptr),"reset list");
    }
    void submit() {
        check(list->Close(),"close list");
        ID3D12CommandList* lists[]={list.Get()};
        queue->ExecuteCommandLists(1,lists);
        check(queue->Signal(local.Get(),++serial),"local signal");
    }
    void wait() {
        check(local->SetEventOnCompletion(serial,event.value),"local completion");
        if (WaitForSingleObject(event.value,10000)!=WAIT_OBJECT_0) throw std::runtime_error("GPU timeout");
    }
};
template<class T> ComPtr<T> open(Gpu& gpu,const std::wstring& name) {
    Handle handle;
    check(gpu.device->OpenSharedHandleByName(name.c_str(),GENERIC_ALL,&handle.value),"open named handle");
    ComPtr<T> object;
    check(gpu.device->OpenSharedHandle(handle.value,IID_PPV_ARGS(&object)),"open shared object");
    return object;
}
D3D12_RESOURCE_DESC buffer(UINT64 size) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width=size; d.Height=1; d.DepthOrArraySize=1; d.MipLevels=1;
    d.SampleDesc.Count=1; d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags=D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;
    return d;
}
void barrier(ID3D12GraphicsCommandList* list,ID3D12Resource* r,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    list->ResourceBarrier(1,&b);
}
LRESULT CALLBACK window_proc(HWND h,UINT m,WPARAM w,LPARAM l) {
    if(m==WM_CLOSE){DestroyWindow(h);return 0;}
    if(m==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(h,m,w,l);
}
void await_fence(ID3D12Fence* f,UINT64 v,HANDLE stop) {
    Handle ready;ready.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!ready.value) throw std::runtime_error("fence event");
    check(f->SetEventOnCompletion(v,ready.value),"shared fence completion");
    HANDLE events[]={ready.value,stop};
    if(WaitForMultipleObjects(2,events,FALSE,10000)!=WAIT_OBJECT_0) throw std::runtime_error("producer stopped or timed out");
}
int run(const std::wstring& session,UINT width,UINT height,UINT frames) {
    Gpu gpu(L"RTX 5080");
    auto input=open<ID3D12Resource>(gpu,session+L".color");
    auto ready=open<ID3D12Fence>(gpu,session+L".ready");
    auto done=open<ID3D12Fence>(gpu,session+L".done");
    Handle stop; stop.value=OpenEventW(SYNCHRONIZE,FALSE,(session+L".stop").c_str());
    if(!stop.value) throw std::runtime_error("stop event");
    const UINT pitch=(width*4+255)&~255u;
    const auto desc=input->GetDesc();
    if(desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || desc.Width<UINT64(pitch)*height)
        throw std::runtime_error("incompatible shared color buffer");
    WNDCLASSW wc{};wc.lpfnWndProc=window_proc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"AtomicWorkerTransport";
    if(!RegisterClassW(&wc)) throw std::runtime_error("register window");
    RECT rect{0,0,LONG(width),LONG(height)};
    AdjustWindowRect(&rect,WS_OVERLAPPEDWINDOW,FALSE);
    HWND window=CreateWindowW(wc.lpszClassName,L"AtomicWorker - transport preview",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,nullptr,nullptr,wc.hInstance,nullptr);
    if(!window) throw std::runtime_error("create window");
    DXGI_SWAP_CHAIN_DESC1 sc{};sc.Width=width;sc.Height=height;sc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    sc.SampleDesc.Count=1;sc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sc.BufferCount=2;sc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> chain1;ComPtr<IDXGISwapChain3> chain;
    check(gpu.factory->CreateSwapChainForHwnd(gpu.queue.Get(),window,&sc,nullptr,nullptr,&chain1),"swapchain");
    check(chain1.As(&chain),"swapchain3");
    ShowWindow(window,SW_SHOW);
    for(UINT64 frame=1;frame<=frames;++frame) {
        MSG msg{};while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){if(msg.message==WM_QUIT)return 0;TranslateMessage(&msg);DispatchMessageW(&msg);}
        await_fence(ready.Get(),frame,stop.value);
        ComPtr<ID3D12Resource> back;
        check(chain->GetBuffer(chain->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&back)),"backbuffer");
        gpu.begin();
        barrier(gpu.list.Get(),back.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.pResource=input.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,width,height,1,pitch};
        to.pResource=back.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        gpu.list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
        barrier(gpu.list.Get(),back.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PRESENT);
        gpu.submit();
        check(gpu.queue->Signal(done.Get(),frame),"consumed fence");
        check(chain->Present(1,0),"present");
        gpu.wait();
    }
    DestroyWindow(window);
    return 0;
}
// Standalone producer exercises the exact cross-process transport without
// requiring a game or NGX. Both processes create only their assigned GPU.
int transport_test(UINT width,UINT height,UINT frames) {
    Gpu gpu(L"RTX 4090");
    const UINT pitch=(width*4+255)&~255u;
    const UINT64 bytes=UINT64(pitch)*height;
    const std::wstring session=L"Local\\AtomicWorker."+std::to_wstring(GetCurrentProcessId());
    D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_DEFAULT;
    props.CreationNodeMask=props.VisibleNodeMask=1;
    auto d=buffer(bytes);
    ComPtr<ID3D12Resource> shared,upload;
    check(gpu.device->CreateCommittedResource(&props,
        D3D12_HEAP_FLAG_SHARED|D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER,&d,
        D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&shared)),"shared color");
    props.Type=D3D12_HEAP_TYPE_UPLOAD;d.Flags=D3D12_RESOURCE_FLAG_NONE;
    check(gpu.device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,
        D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)),"upload");
    ComPtr<ID3D12Fence> ready,done;
    auto flags=D3D12_FENCE_FLAG_SHARED|D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER;
    check(gpu.device->CreateFence(0,flags,IID_PPV_ARGS(&ready)),"ready fence");
    check(gpu.device->CreateFence(0,flags,IID_PPV_ARGS(&done)),"done fence");
    Handle color_handle,ready_handle,done_handle,stop;
    check(gpu.device->CreateSharedHandle(shared.Get(),nullptr,GENERIC_ALL,(session+L".color").c_str(),&color_handle.value),"share color");
    check(gpu.device->CreateSharedHandle(ready.Get(),nullptr,GENERIC_ALL,(session+L".ready").c_str(),&ready_handle.value),"share ready");
    check(gpu.device->CreateSharedHandle(done.Get(),nullptr,GENERIC_ALL,(session+L".done").c_str(),&done_handle.value),"share done");
    stop.value=CreateEventW(nullptr,TRUE,FALSE,(session+L".stop").c_str());
    if(!stop.value)throw std::runtime_error("create stop event");
    wchar_t exe[32768]{};
    if(!GetModuleFileNameW(nullptr,exe,32768))throw std::runtime_error("worker path");
    std::wstring cmd=L"\""+std::wstring(exe)+L"\" --transport-preview "+session+L" "+
        std::to_wstring(width)+L" "+std::to_wstring(height)+L" "+std::to_wstring(frames);
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe,cmd.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi))throw std::runtime_error("launch worker");
    Handle child,thread;child.value=pi.hProcess;thread.value=pi.hThread;
    struct StopOnExit { HANDLE h; ~StopOnExit(){SetEvent(h);} } stop_on_exit{stop.value};
    for(UINT64 frame=1;frame<=frames;++frame) {
        if(frame>1)await_fence(done.Get(),frame-1,child.value);
        void* data=nullptr;
        D3D12_RANGE no_read{0,0};
        check(upload->Map(0,&no_read,&data),"map upload");
        for(UINT y=0;y<height;++y) {
            auto row=reinterpret_cast<UINT*>(static_cast<unsigned char*>(data)+UINT64(y)*pitch);
            for(UINT x=0;x<width;++x)row[x]=0xff000000u|((y+UINT(frame))%256<<16)|((x/4)%256<<8)|((x+UINT(frame))%256);
        }
        upload->Unmap(0,nullptr);
        gpu.begin();
        gpu.list->CopyBufferRegion(shared.Get(),0,upload.Get(),0,bytes);
        gpu.submit();
        check(gpu.queue->Signal(ready.Get(),frame),"produced fence");
        gpu.wait();
    }
    await_fence(done.Get(),frames,child.value);
    if(WaitForSingleObject(child.value,10000)!=WAIT_OBJECT_0)throw std::runtime_error("worker shutdown timeout");
    DWORD code=1;GetExitCodeProcess(child.value,&code);
    std::printf("Transport preview completed %u frames; worker exit %lu\n",frames,code);
    return code==0?0:1;
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc==2 && std::wstring(argv[1])==L"--transport-test") {
        try { return transport_test(1280,720,600); }
        catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
    }
    if(argc!=6 || std::wstring(argv[1])!=L"--transport-preview"){
        std::fprintf(stderr,"AtomicWorker.exe --transport-preview <session> <width> <height> <frames>\n");
        return 2;
    }
    try {
        unsigned long w=std::wcstoul(argv[3],nullptr,10),h=std::wcstoul(argv[4],nullptr,10),n=std::wcstoul(argv[5],nullptr,10);
        if(w==0||h==0||w>8192||h>8192||n==0)throw std::runtime_error("invalid extent or frame count");
        return run(argv[2],UINT(w),UINT(h),UINT(n));
    } catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
