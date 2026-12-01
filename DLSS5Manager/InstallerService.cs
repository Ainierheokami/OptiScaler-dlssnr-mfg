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
        Func<ProxyConflict, ProxyConflictAction>? conflictResolver = null,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() => Install(package, profile, store, progress, conflictResolver, cancellationToken), cancellationToken);
    }

    private static InstallationResult Install(
        PackageInfo package,
        GameProfile profile,
        AppStore store,
        IProgress<string>? progress,
        Func<ProxyConflict, ProxyConflictAction>? conflictResolver,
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
            .Where(path => !Path.GetFileName(path).Equals("package.json", StringComparison.OrdinalIgnoreCase))
            .ToList();

        var proxyPath = Path.Combine(gameDirectory, proxyName);
        if (File.Exists(proxyPath) && !IsOptiScalerProxy(proxyPath))
        {
            var conflict = ReadProxyConflict(proxyPath);
            var action = conflictResolver?.Invoke(conflict) ?? ProxyConflictAction.Cancel;
            if (action == ProxyConflictAction.ChangeProxyName)
                throw new InvalidOperationException("检测到第三方代理，请先更换代理 DLL 文件名后重试。");
            if (action != ProxyConflictAction.BackupAndContinue)
                throw new OperationCanceledException("用户取消了代理 DLL 冲突处理。");
        }

        foreach (var warning in PackageService.ValidateIniFile(Path.Combine(package.RootDirectory, "OptiScaler.ini")))
            progress?.Report($"警告：包内 {warning}");
        foreach (var warning in PackageService.ValidateIniFile(Path.Combine(gameDirectory, "OptiScaler.ini")))
            progress?.Report($"警告：目标目录 {warning}");
        if (!File.Exists(Path.Combine(package.RootDirectory, "OptiScaler.ini")) &&
            !File.Exists(Path.Combine(gameDirectory, "OptiScaler.ini")))
        {
            progress?.Report("警告：包和目标目录都没有 OptiScaler.ini，安装将保留当前运行时默认配置。");
        }

        var deploymentFiles = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var source in packageFiles)
        {
            var relative = Path.GetRelativePath(package.RootDirectory, source);
            if (relative.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase) &&
                File.Exists(Path.Combine(gameDirectory, relative)))
                continue;
            deploymentFiles[relative] = source;
        }
        deploymentFiles[proxyName] = package.OptiScalerPath;

        var touched = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            proxyName
        };
        foreach (var relative in deploymentFiles.Keys)
            touched.Add(relative);
        foreach (var managedProxyName in managedProxyNames)
            touched.Add(managedProxyName);

        var backupDirectory = store.CreateBackupDirectory(profile.Id, package.Version);
        var manifest = new BackupManifest
        {
            GameDirectory = gameDirectory,
            PackageVersion = package.Version,
            ProxyName = proxyName,
            CreatedAt = DateTimeOffset.Now
        };
        var stagingDirectory = Path.Combine(gameDirectory, $".DLSS5Manager-staging-{Guid.NewGuid():N}");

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

            progress?.Report("正在暂存并校验 OptiScaler 文件...");
            Directory.CreateDirectory(stagingDirectory);
            foreach (var deployment in deploymentFiles)
            {
                cancellationToken.ThrowIfCancellationRequested();
                var stagedPath = Path.Combine(stagingDirectory, deployment.Key);
                Directory.CreateDirectory(Path.GetDirectoryName(stagedPath)!);
                File.Copy(deployment.Value, stagedPath, true);
                if (!File.Exists(stagedPath) || new FileInfo(stagedPath).Length != new FileInfo(deployment.Value).Length)
                    throw new IOException($"暂存文件校验失败：{deployment.Key}");
            }

            progress?.Report("正在原子替换 OptiScaler 文件...");
            foreach (var deployment in deploymentFiles)
            {
                var stagedPath = Path.Combine(stagingDirectory, deployment.Key);
                var destination = Path.Combine(gameDirectory, deployment.Key);
                Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
                File.Move(stagedPath, destination, true);
            }

            var copied = deploymentFiles.Count;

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
            catch (Exception rollbackException)
            {
                manifest.RollbackRequired = true;
                try
                {
                    WriteManifest(backupDirectory, manifest);
                }
                catch
                {
                    // The original rollback exception remains the actionable failure.
                }
                throw new InvalidOperationException(
                    $"安装失败且自动回滚失败。请使用备份清单手动恢复：{AppStore.ManifestPath(backupDirectory)}",
                    rollbackException);
            }
            throw;
        }
        finally
        {
            if (!manifest.RollbackRequired && Directory.Exists(stagingDirectory))
            {
                try
                {
                    Directory.Delete(stagingDirectory, true);
                }
                catch (Exception cleanupException)
                {
                    progress?.Report($"警告：暂存目录清理失败：{cleanupException.Message}");
                }
            }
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

    private static ProxyConflict ReadProxyConflict(string path)
    {
        try
        {
            var info = FileVersionInfo.GetVersionInfo(path);
            return new ProxyConflict(path, info.OriginalFilename ?? string.Empty, info.ProductName ?? string.Empty);
        }
        catch (Exception ex)
        {
            return new ProxyConflict(path, string.Empty, $"无法读取版本信息：{ex.Message}");
        }
    }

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
