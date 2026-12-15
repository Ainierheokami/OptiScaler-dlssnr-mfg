namespace DLSS5Manager;

/// <summary>按显卡推荐运行库，并决定批量更新时每个游戏要动哪些。</summary>
public static class RuntimeAdvisor
{
    public const string KeepRuntimes = "none";
    public const string UpdateInstalled = "installed";
    public const string FillRecommended = "recommended";

    private static readonly Dictionary<string, string> Purposes = new()
    {
        ["sl"] = "Core 输出 DLSS 帧生成时需要",
        ["sr"] = "更新 DLSS 超分画质",
        ["rr"] = "更新光线重建，用于开启光追的游戏",
        ["fg"] = "更新 DLSS 帧生成，需 RTX 40 或更新",
        ["xess"] = "使用 XeSS 超分和帧生成，各品牌显卡可用",
        ["ffx"] = "使用 FSR 超分和帧生成，各品牌显卡可用",
        ["ffxvk"] = "在 Vulkan 游戏里使用 FSR",
        [RuntimeService.SidecarGroup] = "为 RTX 20 / 30 解锁帧生成，需另外开启",
        [RuntimeService.MfgUnlockerGroup] = "解锁多帧生成，需另外开启",
        [RuntimeService.StandaloneGroup] = "不装 Core 时单独使用"
    };

    public static string Purpose(string group) => Purposes.GetValueOrDefault(group, string.Empty);

    public static IReadOnlyList<string> Recommended(string? gpuKind) => gpuKind switch
    {
        SystemProbe.Rtx40 => ["sr", "rr", "fg", "sl"],
        SystemProbe.Rtx20 => ["sr", "rr", "ffx", "xess"],
        _ => ["ffx", "xess"]
    };

    /// <summary>随 Core 一起安装即可生效的组；MFG 解锁类需要用户另外选择和开启。</summary>
    public static bool IsPlain(string group) => group is not
        (RuntimeService.SidecarGroup or RuntimeService.MfgUnlockerGroup or RuntimeService.StandaloneGroup);

    /// <summary>版本不明的文件可能是用户自己放的，始终不动。</summary>
    public static List<RuntimeItem> ForUpdate(
        IReadOnlyList<RuntimeItem> catalog,
        IReadOnlyDictionary<string, RuntimeInstallState> installs,
        string mode,
        string? gpuKind)
    {
        if (mode is not (UpdateInstalled or FillRecommended))
            return [];

        var recommended = Recommended(gpuKind);
        var result = new List<RuntimeItem>();
        foreach (var group in catalog.GroupBy(x => x.Group).Where(x => IsPlain(x.Key)))
        {
            var latest = group.First();
            var state = installs.GetValueOrDefault(group.Key);
            var outdated = state?.State == "mixed" || (state?.State == "installed" && state.Version != latest.Version);
            var missing = state is null or { State: "none" };
            if (outdated || (missing && mode == FillRecommended && recommended.Contains(group.Key)))
                result.Add(latest);
        }
        return result;
    }
}
