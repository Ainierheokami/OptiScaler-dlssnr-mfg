using System.Diagnostics;
using System.Text.Json;

namespace DLSS5Manager;

public static class InstallerService
{
    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true
    };

    private static readonly HashSet<string> AllowedProxyNames = new(StringComparer.OrdinalIgnoreCase)
    {
        "dxgi.dll", "winmm.dll", "version.dll", "d3d12.dll", "dbghelp.dll", "wininet.dll", "winhttp.dll", "nvapi64.dll", "nvngx.dll"
    };

    public static string? DetectInstalledVersion(GameProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.InstallDirectory))
            return null;

        var proxyPath = Path.Combine(profile.InstallDirectory, NormalizeProxyName(profile.ProxyName));
        if (!File.Exists(proxyPath))
            return null;

        try
        {
            var info = FileVersionInfo.GetVersionInfo(proxyPath);
            var original = info.OriginalFilename ?? string.Empty;
            var product = info.ProductName ?? string.Empty;
            if (!original.Equals("OptiScaler.dll", StringComparison.OrdinalIgnoreCase) &&
                !product.Contains("OptiScaler", StringComparison.OrdinalIgnoreCase) &&
                !(info.ProductVersion ?? string.Empty).StartsWith("heokami-", StringComparison.OrdinalIgnoreCase))
                return null;

            return info.ProductVersion?.Trim();
        }
        catch
        {
            return null;
        }
    }

    public static async Task<InstallationResult> InstallAsync(
        PackageInfo package,
        GameProfile profile,
        AppStore store,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        ValidateProfile(profile);
        var gameDirectory = Path.GetFullPath(profile.InstallDirectory);
        var proxyName = NormalizeProxyName(profile.ProxyName);
        if (!Directory.Exists(gameDirectory))
            throw new DirectoryNotFoundException($"游戏目录不存在：{gameDirectory}");

        var packageFiles = Directory.EnumerateFiles(package.RootDirectory, "*", SearchOption.AllDirectories)
            .Where(path => !Path.GetFileName(path).Equals("OptiScaler.dll", StringComparison.OrdinalIgnoreCase))
            .ToList();

        var touched = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            proxyName
        };
        foreach (var source in packageFiles)
        {
            var relative = Path.GetRelativePath(package.RootDirectory, source);
            if (relative.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase) &&
                File.Exists(Path.Combine(gameDirectory, relative)))
                continue;
            touched.Add(relative);
        }

        var backupDirectory = store.CreateBackupDirectory(profile.Id, package.Version);
        var manifest = new BackupManifest
        {
            GameDirectory = gameDirectory,
            PackageVersion = package.Version,
            ProxyName = proxyName,
            CreatedAt = DateTimeOffset.Now
        };

        try
        {
            progress?.Report($"正在备份 {touched.Count} 个目标文件...");
            foreach (var relative in touched.OrderBy(x => x, StringComparer.OrdinalIgnoreCase))
            {
                cancellationToken.ThrowIfCancellationRequested();
                var destination = Path.Combine(gameDirectory, relative);
                var entry = new BackupEntry
                {
                    RelativePath = relative,
                    ExistedBefore = File.Exists(destination)
                };
                if (entry.ExistedBefore)
                {
                    var backupFile = Path.Combine(backupDirectory, "files", relative);
                    Directory.CreateDirectory(Path.GetDirectoryName(backupFile)!);
                    File.Copy(destination, backupFile, true);
                    entry.BackupFile = backupFile;
                }
                manifest.Entries.Add(entry);
            }
            WriteManifest(backupDirectory, manifest);

            var copied = 0;
            progress?.Report("正在安装 OptiScaler 文件...");
            foreach (var source in packageFiles)
            {
                cancellationToken.ThrowIfCancellationRequested();
                var relative = Path.GetRelativePath(package.RootDirectory, source);
                var destination = Path.Combine(gameDirectory, relative);
                if (relative.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase) && File.Exists(destination))
                {
                    progress?.Report("保留已有 OptiScaler.ini");
                    continue;
                }
                Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
                File.Copy(source, destination, true);
                copied++;
            }

            var proxyPath = Path.Combine(gameDirectory, proxyName);
            Directory.CreateDirectory(Path.GetDirectoryName(proxyPath)!);
            File.Copy(package.OptiScalerPath, proxyPath, true);
            copied++;
            progress?.Report($"已安装 {package.DisplayName}，代理文件：{proxyName}");
            return new InstallationResult
            {
                InstalledVersion = package.Version,
                BackupPath = backupDirectory,
                FilesCopied = copied
            };
        }
        catch
        {
            try
            {
                RestoreManifest(manifest);
            }
            catch
            {
                // Keep the original exception. The backup remains available for manual recovery.
            }
            throw;
        }
    }

    public static Task RestoreAsync(GameProfile profile, IProgress<string>? progress = null)
    {
        return Task.Run(() =>
        {
            if (string.IsNullOrWhiteSpace(profile.LastBackupPath))
                throw new InvalidOperationException("这个游戏没有可恢复的备份。");
            var manifestPath = AppStore.ManifestPath(profile.LastBackupPath);
            if (!File.Exists(manifestPath))
                throw new FileNotFoundException("找不到备份清单。", manifestPath);
            var manifest = JsonSerializer.Deserialize<BackupManifest>(File.ReadAllText(manifestPath), JsonOptions)
                ?? throw new InvalidOperationException("备份清单无效。");
            progress?.Report("正在恢复安装前的文件...");
            RestoreManifest(manifest);
            progress?.Report("恢复完成。");
        });
    }

    public static string NormalizeProxyName(string? proxyName)
    {
        var name = Path.GetFileName(proxyName ?? string.Empty);
        if (!AllowedProxyNames.Contains(name))
            throw new InvalidOperationException($"不支持的代理 DLL：{name}");
        return name;
    }

    private static void ValidateProfile(GameProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.InstallDirectory))
            throw new InvalidOperationException("请先为游戏选择安装目录。");
        NormalizeProxyName(profile.ProxyName);
    }

    private static void WriteManifest(string backupDirectory, BackupManifest manifest)
    {
        File.WriteAllText(AppStore.ManifestPath(backupDirectory), JsonSerializer.Serialize(manifest, JsonOptions));
    }

    private static void RestoreManifest(BackupManifest manifest)
    {
        foreach (var entry in manifest.Entries.OrderByDescending(x => x.RelativePath.Length))
        {
            var destination = Path.Combine(manifest.GameDirectory, entry.RelativePath);
            if (entry.ExistedBefore && entry.BackupFile is not null && File.Exists(entry.BackupFile))
            {
                Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
                File.Copy(entry.BackupFile, destination, true);
            }
            else if (File.Exists(destination))
            {
                File.Delete(destination);
            }
        }
    }
}
