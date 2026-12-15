using System.Diagnostics;

namespace DLSS5Manager;

/// <summary>以管理员身份重启时由旧进程传入，普通启动时全部为空。</summary>
public sealed record LaunchOptions(string? DataDirectory, string? GameId, int? WaitForProcess)
{
    public static LaunchOptions Parse(string[] args)
    {
        string? Value(string name)
        {
            var index = Array.IndexOf(args, name);
            return index >= 0 && index + 1 < args.Length ? args[index + 1] : null;
        }

        return new LaunchOptions(
            Value("--data-dir"),
            Value("--game"),
            int.TryParse(Value("--wait-pid"), out var pid) ? pid : null);
    }
}

internal static class Program
{
    [STAThread]
    private static void Main(string[] args)
    {
        var options = LaunchOptions.Parse(args);
        if (options.WaitForProcess is { } pid)
            WaitForExit(pid);
        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm(options));
    }

    // 普通权限和管理员权限的 WebView2 不能同时使用同一个数据目录，先等旧进程退出
    private static void WaitForExit(int pid)
    {
        try
        {
            using var process = Process.GetProcessById(pid);
            process.WaitForExit(15000);
        }
        catch (ArgumentException)
        {
            // 已经退出
        }
        Thread.Sleep(800);
    }
}
