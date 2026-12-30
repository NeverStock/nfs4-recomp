// OpenGL <-> D3D12 interop for the Windows race upscalers. All calls are
// made on the presentation thread while its GL context is current.
#define NOMINMAX
#include "vendor_upscale.hpp"
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdio>
#include <cstring>
#include <new>

namespace {
using Microsoft::WRL::ComPtr;
using race::Size;

template<class T> bool load(T& proc,const char* name) {
    auto p=wglGetProcAddress(name);
    if (reinterpret_cast<INT_PTR>(p)<=3) return false;
    proc=reinterpret_cast<T>(p);
    return true;
}

struct Interop {
    PFNGLGETUNSIGNEDBYTEVEXTPROC getBytes;
    PFNGLCREATEMEMORYOBJECTSEXTPROC createMemory;
    PFNGLDELETEMEMORYOBJECTSEXTPROC deleteMemory;
    PFNGLMEMORYOBJECTPARAMETERIVEXTPROC parameter;
    PFNGLIMPORTMEMORYWIN32HANDLEEXTPROC importMemory;
    PFNGLCREATETEXTURESPROC createTextures;
    PFNGLTEXTURESTORAGEMEM2DEXTPROC storage;
    PFNGLTEXTUREPARAMETERIPROC textureParameter;
    PFNGLGENSEMAPHORESEXTPROC genSemaphores;
    PFNGLDELETESEMAPHORESEXTPROC deleteSemaphores;
    PFNGLIMPORTSEMAPHOREWIN32HANDLEEXTPROC importSemaphore;
    PFNGLSEMAPHOREPARAMETERUI64VEXTPROC setValue;
    PFNGLSIGNALSEMAPHOREEXTPROC signal;
    PFNGLWAITSEMAPHOREEXTPROC wait;

    bool init() {
        PFNGLGETSTRINGIPROC extension;
        if (!load(extension,"glGetStringi")) return false;
        GLint count=0;
        glGetIntegerv(GL_NUM_EXTENSIONS,&count);
        bool memory=false,semaphore=false;
        for (GLint i=0;i<count;++i) {
            auto name=reinterpret_cast<const char*>(extension(GL_EXTENSIONS,i));
            if (!name) continue;
            memory|=std::strcmp(name,"GL_EXT_memory_object_win32")==0;
            semaphore|=std::strcmp(name,"GL_EXT_semaphore_win32")==0;
        }
        return memory && semaphore &&
            load(getBytes,"glGetUnsignedBytevEXT") &&
            load(createMemory,"glCreateMemoryObjectsEXT") &&
            load(deleteMemory,"glDeleteMemoryObjectsEXT") &&
            load(parameter,"glMemoryObjectParameterivEXT") &&
            load(importMemory,"glImportMemoryWin32HandleEXT") &&
            load(createTextures,"glCreateTextures") &&
            load(storage,"glTextureStorageMem2DEXT") &&
            load(textureParameter,"glTextureParameteri") &&
            load(genSemaphores,"glGenSemaphoresEXT") &&
            load(deleteSemaphores,"glDeleteSemaphoresEXT") &&
            load(importSemaphore,"glImportSemaphoreWin32HandleEXT") &&
            load(setValue,"glSemaphoreParameterui64vEXT") &&
            load(signal,"glSignalSemaphoreEXT") &&
            load(wait,"glWaitSemaphoreEXT");
    }
};

struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 retire=0;

    bool open(ID3D12Device* device) {
        if (list) return SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(),nullptr));
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        return SUCCEEDED(device->CreateCommandAllocator(direct,IID_PPV_ARGS(allocator.GetAddressOf()))) &&
               SUCCEEDED(device->CreateCommandList(0,direct,allocator.Get(),nullptr,IID_PPV_ARGS(list.GetAddressOf())));
    }
};

enum { Color, Depth, Motion, Result, Textures };
enum { FromGL, FromDX, Fences };
constexpr GLenum layouts[Textures]={GL_LAYOUT_GENERAL_EXT,GL_LAYOUT_GENERAL_EXT,
                                    GL_LAYOUT_GENERAL_EXT,GL_LAYOUT_GENERAL_EXT};

struct Bridge {
    HGLRC context=wglGetCurrentContext();
    Interop gl{};
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence[Fences];
    ComPtr<ID3D12Resource> surface[Textures];
    // NVIDIA can defer the import beyond the return of glImport*.
    // Keep the shared handles alive for the lifetime of the GL objects.
    HANDLE sharedTextures[Textures]{},sharedFences[Fences]{};
    GLuint memory[Textures]{},texture[Textures]{},semaphore[Fences]{};
    Slot slots[8];
    Slot* recording=nullptr;
    GLuint64 serial=0;
    unsigned mask=0;
    DXGI_ADAPTER_DESC1 info{};
    bool queried=false;
    bool amd=false,nvidia=false,first=true;
    int mode=0;
    Size input{},output{};

    static bool check(const char* operation) {
        GLenum error=glGetError();
        if (error==GL_NO_ERROR) return true;
        std::fprintf(stderr,"[Upscale] %s failed (GL 0x%x)\n",operation,error);
        return false;
    }

    bool waitFor(UINT64 value) {
        if (!value || fence[FromDX]->GetCompletedValue()>=value) return true;
        HANDLE ready=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if (!ready) return false;
        bool done=SUCCEEDED(fence[FromDX]->SetEventOnCompletion(value,ready)) &&
                  WaitForSingleObject(ready,5000)==WAIT_OBJECT_0;
        CloseHandle(ready);
        return done;
    }

    void release() {
        if (recording) {
            recording->list->Close();
            recording=nullptr;
        }
        // The GL fence signal has been flushed even if the window closed
        // and GL can no longer be called. Drain before deleting any surfaces.
        bool current=wglGetCurrentContext()==context;
        if (current && mode) glFinish();
        if (!waitFor(serial)) std::fprintf(stderr,"[Upscale] D3D12 queue drain failed\n");
        if (mode==6) race::nvidia_reset();
        else if (mode) race::amd_release();
        if (current) {
            if (texture[0]) glDeleteTextures(Textures,texture);
            if (memory[0]) gl.deleteMemory(Textures,memory);
        }
        for (unsigned i=0;i<Textures;++i) {
            if (sharedTextures[i]) CloseHandle(sharedTextures[i]);
            sharedTextures[i]=nullptr;
            memory[i]=texture[i]=0;
            surface[i].Reset();
        }
        first=true;
        mode=0;
    }

    ~Bridge() {
        release();
        if (amd) race::amd_release();
        if (nvidia) race::nvidia_release();
        if (semaphore[0] && wglGetCurrentContext()==context) gl.deleteSemaphores(Fences,semaphore);
        for (auto handle:sharedFences) if (handle) CloseHandle(handle);
    }

    bool init() {
        if (!gl.init()) return false;
        LUID luid{};
        GLint nodes=0;
        gl.getBytes(GL_DEVICE_LUID_EXT,reinterpret_cast<GLubyte*>(&luid));
        glGetIntegerv(GL_DEVICE_NODE_MASK_EXT,&nodes);
        if (glGetError()!=GL_NO_ERROR || nodes!=1) return false;
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()))) ||
            FAILED(factory->EnumAdapterByLuid(luid,IID_PPV_ARGS(adapter.GetAddressOf()))) ||
            FAILED(adapter->GetDesc1(&info)) || (info.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) ||
            FAILED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(device.GetAddressOf()))))
            return false;
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&desc,IID_PPV_ARGS(queue.GetAddressOf())))) return false;
        gl.genSemaphores(Fences,semaphore);
        for (unsigned i=0;i<Fences;++i) {
            if (FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(fence[i].GetAddressOf()))) ||
                FAILED(device->CreateSharedHandle(fence[i].Get(),nullptr,GENERIC_ALL,nullptr,&sharedFences[i])))
                return false;
            gl.importSemaphore(semaphore[i],GL_HANDLE_TYPE_D3D12_FENCE_EXT,sharedFences[i]);
            if (!check("fence import")) return false;
        }
        return true;
    }

    // No GL calls here. The game waits for this job to complete before
    // publishing vendor modes, dispatching frames or destroying the bridge.
    unsigned probe() {
        if (queried) return mask;
        queried=true;
        amd=true;
        mask=race::amd_modes(device.Get())&0x38u;
        if (info.VendorId==0x10de) {
            nvidia=true;
            mask|=race::nvidia_modes(device.Get())&0x40u;
        }
        std::fprintf(stderr,"[Upscale] GL/D3D12 adapter %04x:%04x, supported 0x%x\n",
                     info.VendorId,info.DeviceId,mask);
        return mask;
    }

    bool allocate(unsigned index,Size size,DXGI_FORMAT format,GLenum internal) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=size.width;
        desc.Height=size.height;
        desc.DepthOrArraySize=desc.MipLevels=1;
        desc.Format=format;
        desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags=index==Result?D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS:D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_SHARED,&desc,
                D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(surface[index].GetAddressOf()))) ||
            FAILED(device->CreateSharedHandle(surface[index].Get(),nullptr,GENERIC_ALL,nullptr,&sharedTextures[index])))
            return false;
        const GLint dedicated=GL_TRUE;
        gl.parameter(memory[index],GL_DEDICATED_MEMORY_OBJECT_EXT,&dedicated);
        // D3D12_RESOURCE describes a committed image, so size and offset are zero.
        gl.importMemory(memory[index],0,GL_HANDLE_TYPE_D3D12_RESOURCE_EXT,sharedTextures[index]);
        if (!check("memory import")) return false;
        GLuint name=texture[index];
        gl.storage(name,1,internal,size.width,size.height,memory[index],0);
        const GLint filter=index==Result?GL_LINEAR:GL_NEAREST;
        gl.textureParameter(name,GL_TEXTURE_MIN_FILTER,filter);
        gl.textureParameter(name,GL_TEXTURE_MAG_FILTER,filter);
        gl.textureParameter(name,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        gl.textureParameter(name,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        return check("texture storage");
    }

    bool prepare(int id,Size in,Size out) {
        gl.createMemory(Textures,memory);
        gl.createTextures(GL_TEXTURE_2D,Textures,texture);
        if (!allocate(Color,in,DXGI_FORMAT_R16G16B16A16_FLOAT,GL_RGBA16F) ||
            !allocate(Depth,in,DXGI_FORMAT_R32_FLOAT,GL_R32F) ||
            !allocate(Motion,in,DXGI_FORMAT_R16G16_FLOAT,GL_RG16F) ||
            !allocate(Result,out,DXGI_FORMAT_R16G16B16A16_FLOAT,GL_RGBA16F)) return false;
        mode=id; input=in; output=out;
        return true;
    }

    bool begin(unsigned* ids) {
        if (recording) return false;
        auto completed=fence[FromDX]->GetCompletedValue();
        if (completed==UINT64_MAX) return false;
        // Only apply back-pressure if all eight allocators are in flight.
        Slot* next=&slots[0];
        for (auto& slot:slots) {
            if (slot.retire<next->retire) next=&slot;
            if (next->retire<=completed) break;
        }
        if (next->retire>completed && !waitFor(next->retire)) return false;
        if (!next->open(device.Get())) return false;
        recording=next;
        std::memcpy(ids,texture,sizeof(texture));
        return true;
    }

    void transition(ID3D12GraphicsCommandList* list,bool acquire) {
        D3D12_RESOURCE_BARRIER barriers[Textures]{};
        for (unsigned i=0;i<Textures;++i) {
            auto state=i==Result?D3D12_RESOURCE_STATE_UNORDERED_ACCESS:D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            auto& b=barriers[i];
            b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource=surface[i].Get();
            b.Transition.StateBefore=acquire?D3D12_RESOURCE_STATE_COMMON:state;
            b.Transition.StateAfter=acquire?state:D3D12_RESOURCE_STATE_COMMON;
        }
        list->ResourceBarrier(Textures,barriers);
    }

    bool end(float x,float y,float ms,float fov,bool reset) {
        if (!recording || context!=wglGetCurrentContext()) return false;
        Slot* slot=recording;
        recording=nullptr;
        auto list=slot->list.Get();
        transition(list,true);
        race::UpscaleFrame frame{mode,input,output,device.Get(),list,
            surface[Color].Get(),surface[Depth].Get(),surface[Motion].Get(),surface[Result].Get(),
            x,y,ms,fov,reset||first};
        const bool ok=mode==6?race::nvidia_dispatch(frame):race::amd_dispatch(frame);
        transition(list,false);
        if (FAILED(list->Close()) || !ok || glGetError()!=GL_NO_ERROR) return false;

        // Two monotonic timelines. The GL signal includes sampling the
        // previous result, and the GL wait covers reuse of all three inputs.
        const GLuint64 next=serial+1;
        gl.setValue(semaphore[FromGL],GL_D3D12_FENCE_VALUE_EXT,&next);
        gl.signal(semaphore[FromGL],0,nullptr,Textures,texture,layouts);
        glFlush();
        if (glGetError()!=GL_NO_ERROR || FAILED(queue->Wait(fence[FromGL].Get(),next))) return false;
        ID3D12CommandList* commands[]={list};
        queue->ExecuteCommandLists(1,commands);
        if (FAILED(queue->Signal(fence[FromDX].Get(),next))) return false;
        slot->retire=serial=next;
        first=false;
        gl.setValue(semaphore[FromDX],GL_D3D12_FENCE_VALUE_EXT,&next);
        gl.wait(semaphore[FromDX],0,nullptr,Textures,texture,layouts);
        return glGetError()==GL_NO_ERROR;
    }
};

// Explicit teardown on the GL thread keeps driver calls out of DllMain.
Bridge* bridge;
}

#define UPSCALE_API extern "C" __declspec(dllexport)
UPSCALE_API void nfs4_upscale_shutdown() {
    delete bridge;
    bridge=nullptr;
}

UPSCALE_API void nfs4_upscale_release() {
    if (!bridge) return;
    if (bridge->context!=wglGetCurrentContext()) nfs4_upscale_shutdown();
    else bridge->release();
}

UPSCALE_API int nfs4_upscale_init() {
    auto current=wglGetCurrentContext();
    if (!current) return 0;
    if (bridge && bridge->context!=current) nfs4_upscale_shutdown();
    if (!bridge) {
        bridge=new(std::nothrow) Bridge;
        if (!bridge || !bridge->init()) {
            nfs4_upscale_shutdown();
            return 0;
        }
    }
    return 1;
}

UPSCALE_API unsigned nfs4_upscale_probe() {
    return bridge ? bridge->probe() : 0;
}

UPSCALE_API unsigned nfs4_upscale_modes() {
    return nfs4_upscale_init() ? nfs4_upscale_probe() : 0;
}

UPSCALE_API int nfs4_upscale_begin(int mode,unsigned iw,unsigned ih,unsigned ow,unsigned oh,unsigned* ids) {
    if (!ids || mode<3 || mode>6 || !iw || !ih || !ow || !oh || iw>ow || ih>oh ||
        ow>D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || oh>D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) return 0;
    if (bridge && bridge->mode && (mode!=bridge->mode || iw!=bridge->input.width || ih!=bridge->input.height ||
        ow!=bridge->output.width || oh!=bridge->output.height)) nfs4_upscale_release();
    if (!(nfs4_upscale_modes()&(1u<<mode))) return 0;
    if (!bridge->mode && !bridge->prepare(mode,{iw,ih},{ow,oh})) {
        std::fprintf(stderr,"[Upscale] shared texture allocation failed: %ux%u -> %ux%u\n",iw,ih,ow,oh);
        nfs4_upscale_release();
        return 0;
    }
    return bridge->begin(ids);
}

UPSCALE_API int nfs4_upscale_end(float x,float y,float ms,float fov,int reset) {
    return bridge && bridge->end(x,y,ms,fov,reset!=0);
}
