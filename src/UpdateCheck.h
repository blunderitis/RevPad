#pragma once

#include "UpdateManifest.h"
#include <future>

// Each window consumes only its own result. Closing it discards the future.
// The download owns its stream and never references a window or settings.
class UpdateCheck
{
public:
    static constexpr UINT_PTR timer = 109;
    bool start(HWND window, bool manual);
    void poll(HWND window);

private:
    std::future<std::optional<Updates::Package>> result;
    bool requested = false;
};
