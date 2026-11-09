using System.Diagnostics;
using System.Reflection;
using System.Text;

namespace DLSS5Manager;

public sealed class DiagnosticsOptions
{
    /// <summary>How far back to read Windows event logs and look for dumps.</summary>
    public int EventHours { get; init; } = 24;

    /// <summary>Copy existing crash dumps of the game into the bundle (size-capped by the collector).</summary>
    public bool IncludeDumps { get; init; } = true;

    /// <summary>
    /// Turn on per-user Windows Error Reporting LocalDumps for the game's executables, so the next
    /// crash leaves a dump. This is the only option that changes anything outside the bundle (HKCU).
    /// </summary>
    public bool ConfigureLocalDumps { get; init; }
}

public sealed class DiagnosticsResult
{
    public required string Folder { get; init; }
    public string? ZipPath { get; init; }
}

/// <summary>
/// Runs the same collector that ships in the Core package (Collect-OptiScalerDiagnostics.ps1), so a
/// bundle made here has the layout a bundle made from the game folder has. The script is embedded in
/// the manager: games installed from an older package, or with the script deleted, still work.
/// </summary>
public static class DiagnosticsService
{
    private const string ScriptResourceName = "Collect-OptiScalerDiagnostics.ps1";

    public static string DiagnosticsDirectory(AppStore store) => Path.Combine(store.DataDirectory, "diagnostics");

    public static async Task<DiagnosticsResult> CollectAsync(
        GameProfile profile,
        AppStore store,
        DiagnosticsOptions options,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(profile.InstallDirectory) || !Directory.Exists(profile.InstallDirectory))
            throw new DirectoryNotFoundException($"游戏目录不存在：{profile.InstallDirectory}");

        var scriptPath = ExtractScript(store);
        var outputRoot = Path.Combine(
            DiagnosticsDirectory(store),
            $"OptiScaler-Diagnostics-{SafeName(profile.Name)}-{DateTime.Now:yyyyMMdd-HHmmss}");
        Directory.CreateDirectory(DiagnosticsDirectory(store));

        var startInfo = new ProcessStartInfo
        {
            FileName = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe"),
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8
        };
        // ArgumentList quotes each value, so paths with spaces or quotes cannot break the command line.
        foreach (var argument in new[]
                 {
                     "-NoLogo", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
                     "-File", scriptPath,
                     "-InstallRoot", Path.GetFullPath(profile.InstallDirectory),
                     "-OutputRoot", outputRoot,
                     "-EventHours", Math.Clamp(options.EventHours, 1, 336).ToString(),
                     "-Zip"
                 })
            startInfo.ArgumentList.Add(argument);
        if (options.IncludeDumps)
            startInfo.ArgumentList.Add("-IncludeDumps");
        if (options.ConfigureLocalDumps)
            startInfo.ArgumentList.Add("-ConfigureLocalDumps");

        progress?.Report("正在收集日志、配置和系统事件（dxdiag 可能需要十几秒）...");

        using var process = new Process { StartInfo = startInfo };
        var errors = new StringBuilder();
        process.OutputDataReceived += (_, e) =>
        {
            // The collector prints counts ("Copied dumps: 2"); paths are reported from here instead,
            // because Windows PowerShell writes redirected output in the OEM code page.
            if (!string.IsNullOrWhiteSpace(e.Data) && !e.Data.Contains(":\\", StringComparison.Ordinal))
                progress?.Report(e.Data.Trim());
        };
        process.ErrorDataReceived += (_, e) =>
        {
            if (!string.IsNullOrWhiteSpace(e.Data))
                errors.AppendLine(e.Data.Trim());
        };

        if (!process.Start())
            throw new InvalidOperationException("无法启动 Windows PowerShell。");
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();

        try
        {
            await process.WaitForExitAsync(cancellationToken);
        }
        catch (OperationCanceledException)
        {
            try { process.Kill(entireProcessTree: true); } catch { /* already gone */ }
            throw;
        }

        if (process.ExitCode != 0 || !Directory.Exists(outputRoot))
        {
            var detail = errors.Length > 0 ? errors.ToString().Trim() : $"退出代码 {process.ExitCode}";
            throw new InvalidOperationException($"诊断收集脚本失败：{detail}");
        }

        var zipPath = outputRoot + ".zip";
        return new DiagnosticsResult
        {
            Folder = outputRoot,
            ZipPath = File.Exists(zipPath) ? zipPath : null
        };
    }

    private static string ExtractScript(AppStore store)
    {
        var toolsDirectory = Path.Combine(store.DataDirectory, "tools");
        Directory.CreateDirectory(toolsDirectory);
        var scriptPath = Path.Combine(toolsDirectory, ScriptResourceName);

        using var resource = Assembly.GetExecutingAssembly().GetManifestResourceStream(ScriptResourceName)
            ?? throw new InvalidOperationException("管理器中缺少诊断收集脚本，请重新构建 DLSS5 Manager。");
        // Rewritten every time so an updated manager never runs a stale copy.
        using var file = File.Create(scriptPath);
        resource.CopyTo(file);
        return scriptPath;
    }

    private static string SafeName(string name)
    {
        var builder = new StringBuilder(name.Length);
        foreach (var ch in name)
            builder.Append(char.IsAsciiLetterOrDigit(ch) || ch is '-' or '_' ? ch : '_');
        var safe = builder.ToString().Trim('_');
        return safe.Length == 0 ? "game" : safe.Length > 40 ? safe[..40] : safe;
    }
}
