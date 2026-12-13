#pragma once

#include <windows.h>
#include <cstdint>

namespace mgpu::ngx_forwarder
{
    using result = std::uint32_t;

    result create(void *target, void *command_list, unsigned int feature,
                  void *parameters, void **handle);
    result evaluate(void *target, void *command_list, void *handle,
                    void *parameters, void *callback);
    result release(void *target, void *handle);
    bool available();
}
