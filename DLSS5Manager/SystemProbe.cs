using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text.RegularExpressions;

namespace DLSS5Manager;

/// <summary>Kind 决定推荐哪些运行库：rtx40（40 系及更新）、rtx20（20 / 30 系）、other。</summary>
public sealed record GpuInfo(string Name, string Kind);

/// <summary>只读地了解本机和游戏目录：显卡、写入权限、反作弊组件。</summary>
public static partial class SystemProbe
{
    public const string Rtx40 = "rtx40";
    public const string Rtx20 = "rtx20";
    public const string Other = "other";

    private static readonly string[] AntiCheatNames =
    [
        "AntiCheatExpert", "EasyAntiCheat", "EasyAntiCheat_EOS", "BattlEye", "TenProtect",
        "HoYoKProtect.sys", "mhyprot2.sys", "mhyprot3.sys", "start_protected_game.exe"
    ];

    public static bool IsElevated { get; } = CheckElevated();

    /// <summary>取本机最合适的独立显卡，忽略远程桌面和串流软件的虚拟显示器。</summary>
    public static GpuInfo? DetectGpu() => EnumerateAdapters()
        .Select(name => new GpuInfo(name, Classify(name)))
        .OrderBy(x => x.Kind switch { Rtx40 => 0, Rtx20 => 1, _ => 2 })
        .FirstOrDefault();

    public static string Classify(string name)
    {
        if (!name.Contains("RTX", StringComparison.OrdinalIgnoreCase))
            return Other;
        // 专业卡的型号数字与代际无关，先按架构名判断
        if (name.Contains("Ada", StringComparison.OrdinalIgnoreCase) ||
            name.Contains("Blackwell", StringComparison.OrdinalIgnoreCase))
            return Rtx40;
        var match = GeForceModel().Match(name);
        return match.Success && int.Parse(match.Groups[1].Value) >= 40 ? Rtx40 : Rtx20;
    }

    /// <summary>实际试写一次，ACL 判断不了安全软件和受控文件夹的拦截。</summary>
    public static bool CanWrite(string directory)
    {
        var probe = Path.Combine(directory, $".dlss5manager-{Guid.NewGuid():N}.tmp");
        try
        {
            using var stream = new FileStream(
                probe, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose);
            return true;
        }
        catch (Exception ex) when (ex is UnauthorizedAccessException or IOException)
        {
            return false;
        }
    }

    /// <summary>返回发现的反作弊组件名。只看游戏自己的目录，不扫描其他游戏。</summary>
    public static string? DetectAntiCheat(string installDirectory)
    {
        foreach (var directory in GameDirectories(installDirectory))
        {
            foreach (var name in AntiCheatNames)
            {
                if (Path.Exists(Path.Combine(directory, name)))
                    return Path.GetFileNameWithoutExtension(name);
            }
        }
        return null;
    }

    private static IEnumerable<string> GameDirectories(string installDirectory)
    {
        var current = new DirectoryInfo(installDirectory);
        yield return current.FullName;
        // Unreal 的主程序在 <游戏>\<项目>\Binaries\Win64，反作弊通常放在上面几层
        if (current.Parent?.Name.Equals("Binaries", StringComparison.OrdinalIgnoreCase) != true)
            yield break;
        for (var i = 0; i < 3 && current.Parent is { Parent: not null } parent; i++)
        {
            current = parent;
            yield return current.FullName;
        }
    }

    private static bool CheckElevated()
    {
        using var identity = WindowsIdentity.GetCurrent();
        return new WindowsPrincipal(identity).IsInRole(WindowsBuiltInRole.Administrator);
    }

    private static List<string> EnumerateAdapters()
    {
        var names = new List<string>();
        var device = new DisplayDevice { Size = Marshal.SizeOf<DisplayDevice>() };
        for (uint i = 0; EnumDisplayDevices(null, i, ref device, 0); i++)
        {
            if (VendorId().IsMatch(device.DeviceId) && !names.Contains(device.DeviceString))
                names.Add(device.DeviceString);
            device.Size = Marshal.SizeOf<DisplayDevice>();
        }
        return names;
    }

    [GeneratedRegex(@"GeForce RTX\s*(\d{2})\d{2}", RegexOptions.IgnoreCase)]
    private static partial Regex GeForceModel();

    [GeneratedRegex("VEN_(10DE|1002|8086)", RegexOptions.IgnoreCase)]
    private static partial Regex VendorId();

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct DisplayDevice
    {
        public int Size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceString;
        public int StateFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceId;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceKey;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "EnumDisplayDevicesW")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EnumDisplayDevices(string? device, uint index, ref DisplayDevice info, uint flags);
}
