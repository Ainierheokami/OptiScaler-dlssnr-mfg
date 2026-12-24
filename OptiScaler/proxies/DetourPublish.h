#pragma once

#include <detours/detours.h>

// 挂钩一提交就对所有线程生效。必须在提交前先写好原函数指针，否则其他线程此时进入钩子会调用空指针，
// 表现为游戏偶发启动失败、进程残留。
// addr 传入目标函数地址，成功后变为 trampoline；original 是钩子函数用来回调原函数的指针。
template <typename PFN> inline LONG AttachAndPublish(PFN& addr, PVOID method, PFN* original)
{
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());

    PDETOUR_TRAMPOLINE trampoline = nullptr;
    const LONG attachResult = DetourAttachEx(&(PVOID&) addr, method, &trampoline, nullptr, nullptr);

    if (attachResult == NO_ERROR && original != nullptr)
        *original = reinterpret_cast<PFN>(trampoline);

    // DetourAttachEx 失败时，提交会返回同一个错误并回滚
    const LONG result = DetourTransactionCommit();

    if (result != NO_ERROR && original != nullptr)
        *original = nullptr;

    return result;
}
