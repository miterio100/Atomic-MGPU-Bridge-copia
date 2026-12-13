#include <cstdint>

using result = std::uint32_t;
using create_fn = result (__cdecl *)(void *, unsigned int, void *, void **);
using evaluate_fn = result (__cdecl *)(void *, void *, void *, void *);
using release_fn = result (__cdecl *)(void *);

// Keep a real call frame in this DLL. The NVIDIA snippet checks the module
// owning its return address; tail-call forwarding would expose the add-on again.
extern "C" __declspec(dllexport) result __cdecl mgpu_forwarder_create(
    void *target, void *command_list, unsigned int feature, void *parameters, void **handle)
{
    if (target == nullptr) return 0xBAD00002u;
    volatile result r = reinterpret_cast<create_fn>(target)(command_list, feature, parameters, handle);
    return r;
}

extern "C" __declspec(dllexport) result __cdecl mgpu_forwarder_evaluate(
    void *target, void *command_list, void *handle, void *parameters, void *callback)
{
    if (target == nullptr) return 0xBAD00002u;
    volatile result r = reinterpret_cast<evaluate_fn>(target)(command_list, handle, parameters, callback);
    return r;
}

extern "C" __declspec(dllexport) result __cdecl mgpu_forwarder_release(void *target, void *handle)
{
    if (target == nullptr) return 0xBAD00002u;
    volatile result r = reinterpret_cast<release_fn>(target)(handle);
    return r;
}
