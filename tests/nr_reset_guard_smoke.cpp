#include "../OptiScaler/upscalers/NgxResetGuard.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <variant>

class TestParameters final : public NVSDK_NGX_Parameter
{
  public:
    using Value = std::variant<unsigned int, int>;

    void Set(const char* name, unsigned long long) override { values.erase(name); }
    void Set(const char* name, float) override { values.erase(name); }
    void Set(const char* name, double) override { values.erase(name); }
    void Set(const char* name, unsigned int value) override { values[name] = value; }
    void Set(const char* name, int value) override { values[name] = value; }
    void Set(const char* name, ID3D11Resource*) override { values.erase(name); }
    void Set(const char* name, ID3D12Resource*) override { values.erase(name); }
    void Set(const char* name, void*) override { values.erase(name); }

    NVSDK_NGX_Result Get(const char* name, unsigned long long*) const override { return Missing(name); }
    NVSDK_NGX_Result Get(const char* name, float*) const override { return Missing(name); }
    NVSDK_NGX_Result Get(const char* name, double*) const override { return Missing(name); }

    NVSDK_NGX_Result Get(const char* name, unsigned int* value) const override
    {
        const auto it = values.find(name);
        if (it == values.end() || !std::holds_alternative<unsigned int>(it->second))
            return NVSDK_NGX_Result_Fail;
        *value = std::get<unsigned int>(it->second);
        return NVSDK_NGX_Result_Success;
    }

    NVSDK_NGX_Result Get(const char* name, int* value) const override
    {
        const auto it = values.find(name);
        if (it == values.end() || !std::holds_alternative<int>(it->second))
            return NVSDK_NGX_Result_Fail;
        *value = std::get<int>(it->second);
        return NVSDK_NGX_Result_Success;
    }

    NVSDK_NGX_Result Get(const char* name, ID3D11Resource**) const override { return Missing(name); }
    NVSDK_NGX_Result Get(const char* name, ID3D12Resource**) const override { return Missing(name); }
    NVSDK_NGX_Result Get(const char* name, void**) const override { return Missing(name); }

    void Reset() override { values.clear(); }

    std::unordered_map<std::string, Value> values;

  private:
    NVSDK_NGX_Result Missing(const char*) const { return NVSDK_NGX_Result_Fail; }
};

static unsigned int ReadUnsigned(const TestParameters& parameters)
{
    unsigned int value = 99;
    assert(parameters.Get(NVSDK_NGX_Parameter_Reset, &value) == NVSDK_NGX_Result_Success);
    return value;
}

static int ReadSigned(const TestParameters& parameters)
{
    int value = 99;
    assert(parameters.Get(NVSDK_NGX_Parameter_Reset, &value) == NVSDK_NGX_Result_Success);
    return value;
}

int main()
{
    TestParameters parameters;
    parameters.Set(NVSDK_NGX_Parameter_Reset, 7u);
    {
        ScopedNgxReset guard(&parameters, true);
        assert(ReadUnsigned(parameters) == 1);
    }
    assert(ReadUnsigned(parameters) == 7);

    parameters.Set(NVSDK_NGX_Parameter_Reset, -3);
    {
        ScopedNgxReset guard(&parameters, true);
        assert(ReadSigned(parameters) == 1);
    }
    assert(ReadSigned(parameters) == -3);

    parameters.Reset();
    {
        ScopedNgxReset guard(&parameters, true);
        assert(ReadSigned(parameters) == 1);
    }
    assert(ReadSigned(parameters) == 0);

    parameters.Set(NVSDK_NGX_Parameter_Reset, 11u);
    {
        ScopedNgxReset guard(&parameters, false);
        assert(ReadUnsigned(parameters) == 11);
    }
    assert(ReadUnsigned(parameters) == 11);

    std::puts("NGX reset guard: PASS");
}
