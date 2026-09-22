#pragma once

#include <nvsdk_ngx_params.h>

// Pipeline changes need one NGX temporal reset, but game-owned parameter tables
// are commonly reused for later features and frames. Keep that signal scoped to
// the evaluate call instead of leaving Reset=1 in the caller's table.
class ScopedNgxReset
{
  public:
    ScopedNgxReset(NVSDK_NGX_Parameter* parameters, bool reset)
        : _parameters(parameters), _active(reset && parameters != nullptr)
    {
        if (!_active)
            return;

        // The existing pipeline path writes the reset as an int. Prefer that
        // overload because OptiScaler's parameter table accepts numeric conversions.
        if (_parameters->Get(NVSDK_NGX_Parameter_Reset, &_originalSigned) == NVSDK_NGX_Result_Success)
            _originalKind = OriginalKind::Signed;
        else if (_parameters->Get(NVSDK_NGX_Parameter_Reset, &_originalUnsigned) == NVSDK_NGX_Result_Success)
            _originalKind = OriginalKind::Unsigned;

        switch (_originalKind)
        {
        case OriginalKind::Unsigned:
            _parameters->Set(NVSDK_NGX_Parameter_Reset, 1u);
            break;
        case OriginalKind::Signed:
        case OriginalKind::Missing:
            _parameters->Set(NVSDK_NGX_Parameter_Reset, 1);
            break;
        }
    }

    ~ScopedNgxReset()
    {
        if (!_active)
            return;

        switch (_originalKind)
        {
        case OriginalKind::Unsigned:
            _parameters->Set(NVSDK_NGX_Parameter_Reset, _originalUnsigned);
            break;
        case OriginalKind::Signed:
            _parameters->Set(NVSDK_NGX_Parameter_Reset, _originalSigned);
            break;
        case OriginalKind::Missing:
            _parameters->Set(NVSDK_NGX_Parameter_Reset, 0);
            break;
        }
    }

    ScopedNgxReset(const ScopedNgxReset&) = delete;
    ScopedNgxReset& operator=(const ScopedNgxReset&) = delete;

  private:
    enum class OriginalKind
    {
        Missing,
        Unsigned,
        Signed,
    };

    NVSDK_NGX_Parameter* _parameters = nullptr;
    unsigned int _originalUnsigned = 0;
    int _originalSigned = 0;
    OriginalKind _originalKind = OriginalKind::Missing;
    bool _active = false;
};
