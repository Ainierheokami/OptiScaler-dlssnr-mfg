#pragma once

struct ID3D12CommandQueue;
struct IDXGISwapChain;

namespace Fx
{
void ApplyToFinishedPicture(IDXGISwapChain* swapchain, ID3D12CommandQueue* queue);
}
