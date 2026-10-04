#pragma once

#include <windows.h>
#include <d3d12.h>

#include <SysUtils.h>

// CPU wait for a D3D12 fence event that does not go silent.
//
// The interop bridges queue D3D12 work behind a fence the OTHER API signals (Vulkan or D3D11). If
// that signal never arrives -- the game dropped the command buffer it was attached to, say -- an
// INFINITE wait on the next frame freezes the game with nothing in the log. This still waits for
// as long as it takes (giving up would hand the caller allocators the GPU may still be using), but
// reports every few seconds with the values needed to tell a stranded cross-API wait from a slow
// GPU. A removed device completes fences to UINT64_MAX, which releases the wait on its own.
inline DWORD WaitForFenceEventReported(ID3D12Fence* fence, UINT64 value, HANDLE fenceEvent, const char* what)
{
    constexpr DWORD kSliceMs = 3000;
    DWORD waitedMs = 0;

    for (;;)
    {
        const DWORD result = WaitForSingleObject(fenceEvent, kSliceMs);

        if (result != WAIT_TIMEOUT)
            return result;

        waitedMs += kSliceMs;

        if (fence != nullptr && fence->GetCompletedValue() >= value)
            return WAIT_OBJECT_0;

        LOG_ERROR("{}: still waiting on GPU fence after {} s (completed {}, waiting for {}); a cross-API "
                  "signal may be missing",
                  what, waitedMs / 1000, fence != nullptr ? fence->GetCompletedValue() : 0ull, value);
    }
}
