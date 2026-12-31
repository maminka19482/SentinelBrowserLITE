#pragma once
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>

namespace sbl::media {
// Media components are optional on Windows N. Resolve them only for a validated clip.
struct Platform {
    HMODULE module=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    template<class T> T proc(const char* name) {
        const auto entry=module ? GetProcAddress(module,name) : nullptr;
        T result{};
        static_assert(sizeof(result)==sizeof(entry));
        memcpy(&result,&entry,sizeof(entry));
        return result;
    }
    decltype(&MFStartup) start=proc<decltype(start)>("MFStartup");
    decltype(&MFShutdown) stop=proc<decltype(stop)>("MFShutdown");
    decltype(&MFCreateAttributes) attributes=proc<decltype(attributes)>("MFCreateAttributes");
    decltype(&MFCreateMFByteStreamOnStream) stream=proc<decltype(stream)>("MFCreateMFByteStreamOnStream");
    decltype(&MFCreateAsyncResult) async_result=proc<decltype(async_result)>("MFCreateAsyncResult");
    decltype(&MFInvokeCallback) invoke=proc<decltype(invoke)>("MFInvokeCallback");
    ~Platform() { if (module) FreeLibrary(module); }
};
inline Platform& platform() { static Platform api; return api; }
}
