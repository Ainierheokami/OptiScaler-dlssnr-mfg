#pragma once

#include <cstdint>

// Textures and command lists may be reused; neither identifies a temporal view.
struct DlssNrTemporalContext
{
    std::uint64_t stream = 0;
    unsigned placement = 0;
    bool valid = false;

    bool Observe(std::uint64_t nextStream, bool beforeSr, bool afterRr, bool finishedPicture)
    {
        const unsigned nextPlacement = (beforeSr ? 1u : 0u) | (afterRr ? 2u : 0u) |
                                       (finishedPicture ? 4u : 0u);
        const bool changed = valid && (stream != nextStream || placement != nextPlacement);
        stream = nextStream;
        placement = nextPlacement;
        valid = true;
        return changed;
    }
};
