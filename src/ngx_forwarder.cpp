#include "ngx_forwarder.hpp"
#include "diag.hpp"

#include <cstdio>
#include <cwchar>
#include <iterator>
#include <mutex>

namespace
{
    using call_create = mgpu::ngx_forwarder::result (__cdecl *)(void *, void *, unsigned int, void *, void **);
    using call_evaluate = mgpu::ngx_forwarder::result (__cdecl *)(void *, void *, void *, void *, void *);
    using call_release = mgpu::ngx_forwarder::result (__cdecl *)(void *, void *);

    struct forwarder_api
    {
        HMODULE module = nullptr;
        call_create create = nullptr;
        call_evaluate evaluate = nullptr;
        call_release release = nullptr;
    };

    forwarder_api g_api;
    std::once_flag g_once;

    void load_forwarder()
    {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&load_forwarder), &self))
        {
            mgpu::diag::error("[MGPU][P1.0d] could not locate the add-on module for the NGX caller forwarder.");
            return;
        }

        wchar_t path[MAX_PATH * 2]{};
        const DWORD n = GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
        if (n == 0 || n >= std::size(path))
        {
            mgpu::diag::error("[MGPU][P1.0d] could not read the add-on path for the NGX caller forwarder.");
            return;
        }
        size_t cut = 0;
        for (size_t i = 0; i < n; ++i)
            if (path[i] == L'\\' || path[i] == L'/') cut = i + 1;
        if (cut == 0 || cut + 40 >= std::size(path))
        {
            mgpu::diag::error("[MGPU][P1.0d] invalid add-on path for the NGX caller forwarder.");
            return;
        }
        path[cut] = L'\0';
        wcscat_s(path, L"nvngx.dll_mgpu_forwarder.dll");

        HMODULE module = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (module == nullptr)
        {
            char message[MAX_PATH * 2 + 180];
            snprintf(message, sizeof message,
                     "[MGPU][P1.0d] could not load caller forwarder %ls (GetLastError=%lu).",
                     path, (unsigned long)GetLastError());
            mgpu::diag::error(message);
            return;
        }
        auto c = reinterpret_cast<call_create>(GetProcAddress(module, "mgpu_forwarder_create"));
        auto e = reinterpret_cast<call_evaluate>(GetProcAddress(module, "mgpu_forwarder_evaluate"));
        auto r = reinterpret_cast<call_release>(GetProcAddress(module, "mgpu_forwarder_release"));
        if (c == nullptr || e == nullptr || r == nullptr)
        {
            FreeLibrary(module);
            mgpu::diag::error("[MGPU][P1.0d] caller forwarder is missing one or more exports.");
            return;
        }
        g_api = { module, c, e, r };
        char message[MAX_PATH * 2 + 120];
        snprintf(message, sizeof message, "[MGPU][P1.0d] caller forwarder loaded: %ls", path);
        mgpu::diag::info(message);
    }

    const forwarder_api &api()
    {
        std::call_once(g_once, load_forwarder);
        return g_api;
    }
}

namespace mgpu::ngx_forwarder
{
    bool available() { return api().create != nullptr; }

    result create(void *target, void *command_list, unsigned int feature,
                  void *parameters, void **handle)
    {
        const auto &a = api();
        if (a.create == nullptr) return 0xBAD00002u;
        return a.create(target, command_list, feature, parameters, handle);
    }

    result evaluate(void *target, void *command_list, void *handle,
                    void *parameters, void *callback)
    {
        const auto &a = api();
        if (a.evaluate == nullptr) return 0xBAD00002u;
        return a.evaluate(target, command_list, handle, parameters, callback);
    }

    result release(void *target, void *handle)
    {
        const auto &a = api();
        if (a.release == nullptr) return 0xBAD00002u;
        return a.release(target, handle);
    }
}
