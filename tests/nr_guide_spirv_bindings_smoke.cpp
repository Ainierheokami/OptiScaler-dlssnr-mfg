// Headless regression for the precompiled Vulkan DLSS-NR shaders' descriptor bindings.
//
// DXC maps HLSL b0, t0 and u0 all to SPIR-V binding 0 unless each resource carries [[vk::binding]].
// The guide-upscale shaders shipped that way, so on Vulkan their texture read and image write went
// through the constant buffer's descriptor and lost the device. Every shader below must decorate its
// resources with exactly the bindings its host-side descriptor set layout declares.
#include "../OptiScaler/shaders/dlssnr/precompile/dlssnr_guide_depth_Shader_Vk.h"
#include "../OptiScaler/shaders/dlssnr/precompile/dlssnr_guide_motion_Shader_Vk.h"
#include "../OptiScaler/shaders/dlssnr/precompile/DlssNr_Shader_Vk.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{
std::map<std::string, uint32_t> Bindings(const unsigned char* bytes, size_t size)
{
    assert(size % 4 == 0 && size > 20);
    std::vector<uint32_t> words(size / 4);
    std::memcpy(words.data(), bytes, size);
    assert(words[0] == 0x07230203u);

    std::map<uint32_t, std::string> names;
    std::map<uint32_t, uint32_t> bindingById;

    for (size_t i = 5; i < words.size();)
    {
        const uint32_t op = words[i] & 0xFFFFu;
        const uint32_t count = words[i] >> 16;
        assert(count != 0 && i + count <= words.size());

        if (op == 5 && count > 2) // OpName
            names[words[i + 1]] = reinterpret_cast<const char*>(&words[i + 2]);
        else if (op == 71 && count >= 4 && words[i + 2] == 33) // OpDecorate ... Binding
            bindingById[words[i + 1]] = words[i + 3];

        i += count;
    }

    std::map<std::string, uint32_t> out;
    for (const auto& [id, binding] : bindingById)
        out[names[id]] = binding;
    return out;
}

int g_failures = 0;

void Expect(const char* shader, const std::map<std::string, uint32_t>& actual,
            const std::map<std::string, uint32_t>& expected)
{
    for (const auto& [name, binding] : expected)
    {
        const auto it = actual.find(name);
        if (it == actual.end() || it->second != binding)
        {
            std::printf("FAIL: %s %s binding %d, expected %u\n", shader, name.c_str(),
                        it == actual.end() ? -1 : (int) it->second, binding);
            ++g_failures;
        }
    }
}
} // namespace

int main()
{
    // DlssNr_Guide_Vk: 0 uniform buffer, 1 combined image sampler, 2 storage image.
    const std::map<std::string, uint32_t> guide { { "Params", 0 }, { "gSource", 1 }, { "gTarget", 2 } };
    Expect("guide depth", Bindings(dlssnr_guide_depth_spv, sizeof(dlssnr_guide_depth_spv)), guide);
    Expect("guide motion", Bindings(dlssnr_guide_motion_spv, sizeof(dlssnr_guide_motion_spv)), guide);

    // DlssNr_Vk: the composition pass layout.
    Expect("dlssnr", Bindings(dlssnr_spv, sizeof(dlssnr_spv)),
           { { "Params", 0 }, { "gSource", 1 }, { "gModel", 2 }, { "gOriginal", 3 }, { "gMotion", 4 },
             { "gTarget", 5 }, { "gKeep", 6 }, { "gLinear", 7 } });

    if (g_failures != 0)
        return 1;

    std::puts("PASS: Vulkan DLSS-NR shader bindings match their descriptor set layouts");
    return 0;
}
