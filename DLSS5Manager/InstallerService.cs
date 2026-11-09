using System.Diagnostics;
using System.Text.Json;

namespace DLSS5Manager;

public static class InstallerService
{
    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true
    };

    private static readonly string[] KnownProxyNames =
    [
        "dxgi.dll", "winmm.dll", "version.dll", "d3d12.dll", "dbghelp.dll",
        "wininet.dll", "winhttp.dll", "nvapi64.dll", "nvngx.dll"
    ];

    private static readonly HashSet<string> AllowedProxyNames = new(KnownProxyNames, StringComparer.OrdinalIgnoreCase);

    public static string? DetectInstalledVersion(GameProfile profile)
    {
        var managedProxyName = DetectManagedProxyName(profile);
        if (managedProxyName is null)
            return null;

        return ReadOptiScalerVersion(Path.Combine(profile.InstallDirectory, managedProxyName));
    }

    public static string? DetectManagedProxyName(GameProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.InstallDirectory))
            return null;

        return GetCandidateProxyNames(profile)
            .FirstOrDefault(name => IsOptiScalerProxy(Path.Combine(profile.InstallDirectory, name)));
    }

    // Backing up and copying a package is tens of megabytes of blocking file I/O. It runs on a
    // worker thread so the window keeps painting and the log keeps scrolling; progress is marshalled
    // back to the UI thread by Progress<T>.
    public static Task<InstallationResult> InstallAsync(
        PackageInfo package,
        GameProfile profile,
        AppStore store,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() => Install(package, profile, store, progress, cancellationToken), cancellationToken);
    }

    private static InstallationResult Install(
        PackageInfo package,
        GameProfile profile,
        AppStore store,
        IProgress<string>? progress,
        CancellationToken cancellationToken)
    {
        ValidateProfile(profile);
        var gameDirectory = Path.GetFullPath(profile.InstallDirectory);
        var proxyName = NormalizeProxyName(profile.ProxyName);
        var managedProxyNames = DetectManagedProxyNames(profile);
        if (!Directory.Exists(gameDirectory))
            throw new DirectoryNotFoundException($"游戏目录不存在：{gameDirectory}");

        var packageFiles = Directory.EnumerateFiles(package.RootDirectory, "*", SearchOption.AllDirectories)
            .Where(path => !Path.GetFileName(path).Equals("OptiScaler.dll", StringComparison.OrdinalIgnoreCase))
            .ToList();

        var touched = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            proxyName
        };
        foreach (var managedProxyName in managedProxyNames)
            touched.Add(managedProxyName);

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

            foreach (var staleProxyName in managedProxyNames.Where(name => !name.Equals(proxyName, StringComparison.OrdinalIgnoreCase)))
            {
                var staleProxyPath = Path.Combine(gameDirectory, staleProxyName);
                if (!File.Exists(staleProxyPath))
                    continue;

                File.Delete(staleProxyPath);
                progress?.Report($"已清理旧代理文件：{staleProxyName}");
            }

            progress?.Report($"已安装 {package.DisplayName}，代理文件：{proxyName}");
            return new InstallationResult
            {
                InstalledVersion = package.Version,
                InstalledProxyName = proxyName,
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
            var manifest = LoadLatestManifest(profile);
            progress?.Report("正在恢复最近一次安装前的文件...");
            RestoreManifest(manifest);
            progress?.Report("恢复完成。");
        });
    }

    public static Task UninstallAsync(GameProfile profile, AppStore store, IProgress<string>? progress = null)
    {
        return Task.Run(() =>
        {
            var candidates = LoadBackupManifests(profile, store);
            if (candidates.Count == 0)
                throw new InvalidOperationException("没有找到由管理器创建的安装备份，无法安全卸载。");

            var originalEntries = new Dictionary<string, BackupEntry>(StringComparer.OrdinalIgnoreCase);
            foreach (var candidate in candidates)
            {
                foreach (var entry in candidate.Manifest.Entries)
                {
                    if (!originalEntries.ContainsKey(entry.RelativePath))
                        originalEntries.Add(entry.RelativePath, entry);
                }
            }

            var firstManifest = candidates[0].Manifest;
            var uninstallManifest = new BackupManifest
            {
                GameDirectory = firstManifest.GameDirectory,
                Entries = originalEntries.Values.ToList()
            };

            progress?.Report($"正在卸载 OptiScaler，并恢复 {uninstallManifest.Entries.Count} 个文件...");
            RestoreManifest(uninstallManifest);

            var restoredPaths = new HashSet<string>(originalEntries.Keys, StringComparer.OrdinalIgnoreCase);
            foreach (var proxyName in DetectManagedProxyNames(profile))
            {
                if (restoredPaths.Contains(proxyName))
                    continue;

                var proxyPath = Path.Combine(profile.InstallDirectory, proxyName);
                if (File.Exists(proxyPath) && IsOptiScalerProxy(proxyPath))
                    File.Delete(proxyPath);
            }

            progress?.Report("卸载完成，游戏记录和管理器备份仍会保留。");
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

    private static IEnumerable<string> GetCandidateProxyNames(GameProfile profile)
    {
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        foreach (var candidate in new[] { profile.ManagedProxyName, profile.ProxyName }.Concat(KnownProxyNames))
        {
            var name = Path.GetFileName(candidate ?? string.Empty);
            if (AllowedProxyNames.Contains(name) && seen.Add(name))
                yield return name;
        }
    }

    private static IReadOnlyList<string> DetectManagedProxyNames(GameProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.InstallDirectory))
            return [];

        return GetCandidateProxyNames(profile)
            .Where(name => IsOptiScalerProxy(Path.Combine(profile.InstallDirectory, name)))
            .ToArray();
    }

    private static string? ReadOptiScalerVersion(string path)
    {
        if (!File.Exists(path))
            return null;

        try
        {
            var info = FileVersionInfo.GetVersionInfo(path);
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

    private static bool IsOptiScalerProxy(string path) => ReadOptiScalerVersion(path) is not null;

    private static BackupManifest LoadLatestManifest(GameProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.LastBackupPath))
            throw new InvalidOperationException("这个游戏没有可恢复的备份。");

        var manifestPath = AppStore.ManifestPath(profile.LastBackupPath);
        if (!File.Exists(manifestPath))
            throw new FileNotFoundException("找不到备份清单。", manifestPath);

        return DeserializeManifest(manifestPath);
    }

    private static List<BackupCandidate> LoadBackupManifests(GameProfile profile, AppStore store)
    {
        var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var backupRoot = Path.Combine(store.DataDirectory, "backups", profile.Id);
        if (Directory.Exists(backupRoot))
        {
            foreach (var directory in Directory.EnumerateDirectories(backupRoot))
                paths.Add(AppStore.ManifestPath(directory));
        }

        if (!string.IsNullOrWhiteSpace(profile.LastBackupPath))
            paths.Add(AppStore.ManifestPath(profile.LastBackupPath));

        var candidates = new List<BackupCandidate>();
        foreach (var manifestPath in paths.Where(File.Exists))
        {
            try
            {
                candidates.Add(new BackupCandidate(manifestPath, DeserializeManifest(manifestPath)));
            }
            catch
            {
                // Ignore an incomplete backup and continue with the valid manifests.
            }
        }

        return candidates
            .OrderBy(x => x.Manifest.CreatedAt)
            .ThenBy(x => x.ManifestPath, StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    private static BackupManifest DeserializeManifest(string manifestPath)
    {
        return JsonSerializer.Deserialize<BackupManifest>(File.ReadAllText(manifestPath), JsonOptions)
            ?? throw new InvalidOperationException("备份清单无效。");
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

    private sealed record BackupCandidate(string ManifestPath, BackupManifest Manifest);
}
