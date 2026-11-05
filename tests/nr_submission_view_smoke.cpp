#include "../OptiScaler/shaders/dlssnr/DlssNr_SubmissionView.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

static void Check(bool condition, const char* message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

static ID3D12Resource* Resource(std::uintptr_t identity)
{
    return reinterpret_cast<ID3D12Resource*>(identity);
}

static bool Matches(const DlssNrSubmissionView& view, std::uintptr_t resourceSet,
                    unsigned long long epoch = 4753, unsigned long long history = 1000000,
                    unsigned int width = 2560, unsigned int height = 1440,
                    bool beforeSr = false, bool afterRr = true,
                    bool finished = false, bool residual = false)
{
    return view.Matches(epoch, history, Resource(resourceSet), Resource(resourceSet + 1),
                        Resource(resourceSet + 2), Resource(resourceSet + 3), Resource(resourceSet + 4),
                        width, height, beforeSr, afterRr, finished, residual);
}

int main()
{
    DlssNrSubmissionView view;
    Check(!Matches(view, 10), "an unobserved view has no identity");
    view.Remember(4753, 1000000, Resource(10), Resource(11), Resource(12), Resource(13), Resource(14),
                  2560, 1440, false, true, false, false);
    Check(Matches(view, 10), "the same view and resource set match");

    // PBZ kept one RR handle, 2560x1440 output, 1708x961 guides and the same placement.
    // Its log reported same-size alternate-view skips without a temporal-view reset.
    // The only remaining identity difference is the frame's rotating resource set.
    Check(!view.ResourcesMatch(Resource(20), Resource(21), Resource(22), Resource(23), Resource(24)),
          "the regression really rotates the physical resources");
    Check(Matches(view, 20), "rotating a same-size resource ring must not drop NR");
    Check(view.Matches(4753, 1000000, Resource(10), Resource(21), Resource(12), Resource(13), Resource(14),
                       2560, 1440, false, true, false, false),
          "rotating only depth must not invent another temporal view");
    Check(view.Matches(4753, 1000000, Resource(10), Resource(11), Resource(22), Resource(13), Resource(14),
                       2560, 1440, false, true, false, false),
          "rotating only motion vectors must not invent another temporal view");
    Check(view.Matches(4753, 1000000, Resource(10), Resource(11), Resource(12), Resource(23), Resource(24),
                       2560, 1440, false, true, false, false),
          "rotating the output must not invent another temporal view");

    Check(!Matches(view, 20, 4753, 2000000), "a different NGX history remains a different view");
    Check(!Matches(view, 20, 4753, 1000000, 1920), "a width change still requires another submission");
    Check(!Matches(view, 20, 4753, 1000000, 2560, 1080), "a height change still requires another submission");
    Check(!Matches(view, 20, 4753, 1000000, 2560, 1440, true), "the pre-SR seam remains distinct");
    Check(!Matches(view, 20, 4753, 1000000, 2560, 1440, false, false), "RR and SR remain distinct");
    Check(!Matches(view, 20, 4753, 1000000, 2560, 1440, false, true, true), "the late seam remains distinct");
    Check(!Matches(view, 20, 4753, 1000000, 2560, 1440, false, true, false, true),
          "the residual mode remains distinct");
    Check(!Matches(view, 20, 4754), "the next submission is not conflated with the previous one");
    Check(view.epoch == 4753 && view.historyKey == 1000000 && view.colour == Resource(10),
          "testing a rejected view must not replace the accepted view");
    view.Remember(4754, 2000000, Resource(20), Resource(21), Resource(22), Resource(23), Resource(24),
                  1920, 1080, false, false, false, false);
    Check(Matches(view, 30, 4754, 2000000, 1920, 1080, false, false),
          "a new submission may adopt a different logical view");
    view.valid = false;
    Check(!Matches(view, 20, 4754, 2000000, 1920, 1080, false, false), "reset invalidates the view");
    std::puts("NR submission view: PASS");
}
