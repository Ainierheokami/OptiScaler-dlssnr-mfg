#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace AmpereMfgLoader
{
struct Status
{
    bool Enabled = false;       // AmpereMfgUnlock is on
    bool DllLoaded = false;
    bool ApiSuppressed = false; // Vulkan session: not loaded, native 1X is used
    int MaxGeneratedFrames = 1; // Limit of the loaded provider, 1..5
    std::string Version;        // e.g. "0.4.3-bugfix2"
    std::string ErrorMessage;   // Human-readable error if anything failed
};

Status LastStatus();

/// Generated-frame limit of the loaded provider, 1 while nothing is loaded. Lock-free.
int MaxGeneratedFrames();

/// SM86 0.4.x hooks NVAPI and NGX, so it has to be loaded right before slInit. Runs once.
void TrySetup(bool vulkan);

/// True until TrySetup() has run, when the unlock is enabled.
bool WantsStreamlineInit();

/// The 0.4.x files found in the sidecar folder, whether or not they are loaded.
struct Install
{
    std::filesystem::path Loader;
    std::filesystem::path Ini;
    std::filesystem::path Runtime;
    std::string Version;        // Empty when the build is neither pinned nor listed in the manifest
    int MaxGeneratedFrames = 3; // From the INI, 1..5
    bool XeSSEngine = false;    // [FrameGeneration] Engine=XeSS tops out at 4X
};
std::optional<Install> FindInstall();

/// Changes only [FrameGeneration] MaxGeneratedFrames in the 0.4.x INI; everything else is kept.
bool SetMaxGeneratedFrames(int frames);

/// Checks if an architecture ID represents Turing (SM75).
inline bool IsTuringArch(uint32_t archId)
{
    return (archId == 0x00000160) || ((archId & 0xFFF0) == 0x0160);
}

/// Checks if an architecture ID represents Ampere (SM86).
inline bool IsAmpereArch(uint32_t archId)
{
    return (archId == 0x00000170) || ((archId & 0xFFF0) == 0x0170);
}

} // namespace AmpereMfgLoader
