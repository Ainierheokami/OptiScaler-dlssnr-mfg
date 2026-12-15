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

    public static (string? FileVersion, string? Sha256) DetectInstalledDlssNr(GameProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.InstallDirectory))
            return (null, null);

        var path = Path.Combine(profile.InstallDirectory, "nvngx_dlssnr.dll");
        if (!File.Exists(path))
            return (null, null);

        try
        {
            var info = FileVersionInfo.GetVersionInfo(path);
            var ver = !string.IsNullOrWhiteSpace(info.FileVersion) ? info.FileVersion : info.ProductVersion;
            var normalized = string.IsNullOrWhiteSpace(ver)
                ? "未知版本"
                : ver.Trim().Replace(',', '.').Replace(" ", "");
            var sha = AppStore.ComputeFileSha256(path);
            return (normalized, sha);
        }
        catch
        {
            return ("未知版本", null);
        }
    }

    public static BackupStats GetBackupStats(GameProfile profile, AppStore store)
    {
        var stats = new BackupStats();
        var candidates = LoadBackupManifests(profile, store);
        stats.SnapshotCount = candidates.Count;

        var uniqueBlobs = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var candidate in candidates)
        {
            foreach (var entry in candidate.Manifest.Entries)
            {
                if (!entry.ExistedBefore)
                    continue;

                if (!string.IsNullOrWhiteSpace(entry.Sha256))
                {
                    var blobPath = store.GetBlobPath(entry.Sha256);
                    var size = entry.FileSize ?? (File.Exists(blobPath) ? new FileInfo(blobPath).Length : 0);
                    stats.LogicalBytes += size;
                    if (uniqueBlobs.Add(entry.Sha256) && File.Exists(blobPath))
                        stats.PhysicalBytes += new FileInfo(blobPath).Length;
                }
                else if (!string.IsNullOrWhiteSpace(entry.BackupFile) && File.Exists(entry.BackupFile))
                {
                    var size = new FileInfo(entry.BackupFile).Length;
                    stats.LogicalBytes += size;
                    stats.PhysicalBytes += size;
                }
            }
        }

        stats.UniqueBlobCount = uniqueBlobs.Count;
        return stats;
    }

    public static Task<InstallationResult> InstallAsync(
        PackageInfo package,
        GameProfile profile,
        AppStore store,
        DlssNrEntry? dlssNr = null,
        IProgress<string>? progress = null,
        Func<ProxyConflict, ProxyConflictAction>? conflictResolver = null,
        IReadOnlyList<RuntimeDeployPlan>? runtimes = null,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(
            () => Install(package, profile, store, dlssNr, progress, conflictResolver, runtimes ?? [], cancellationToken),
            cancellationToken);
    }

    public static Task<InstallationResult> DeployDlssNrOnlyAsync(
        DlssNrEntry dlssNr,
        GameProfile profile,
        AppStore store,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() =>
        {
            ValidateProfile(profile);
            var gameDirectory = Path.GetFullPath(profile.InstallDirectory);
            if (!Directory.Exists(gameDirectory))
                throw new DirectoryNotFoundException($"游戏目录不存在：{gameDirectory}");
            if (!File.Exists(dlssNr.StoredPath))
                throw new FileNotFoundException("找不到托管的 nvngx_dlssnr.dll 文件。", dlssNr.StoredPath);

            var deploymentFiles = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
            {
                ["nvngx_dlssnr.dll"] = dlssNr.StoredPath
            };
            var touched = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { "nvngx_dlssnr.dll" };
            var versionLabel = $"dlssnr-{dlssNr.FileVersion}";
            var proxyName = NormalizeProxyName(profile.ManagedProxyName ?? profile.ProxyName);

            return ExecuteAtomicDeploy(
                gameDirectory,
                profile,
                store,
                versionLabel,
                dlssNr.FileVersion,
                proxyName,
                deploymentFiles,
                touched,
                [],
                progress,
                cancellationToken,
                new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { ["nvngx_dlssnr.dll"] = dlssNr.Sha256 });
        }, cancellationToken);
    }

    /// <summary>执行运行库部署计划。不改变 Core 版本和代理名，备份与回滚沿用同一套快照。</summary>
    public static Task<InstallationResult> DeployRuntimeAsync(
        RuntimeDeployPlan plan,
        GameProfile profile,
        AppStore store,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() =>
        {
            if (plan.BlockReason is not null)
                throw new InvalidOperationException(plan.BlockReason);
            ValidateProfile(profile);

            var touched = new HashSet<string>(plan.Files.Keys, StringComparer.OrdinalIgnoreCase);
            touched.UnionWith(plan.Remove);
            return ExecuteAtomicDeploy(
                Path.GetFullPath(profile.InstallDirectory),
                profile,
                store,
                $"{plan.Item.Group}-{plan.Item.Version}",
                null,
                NormalizeProxyName(profile.ManagedProxyName ?? profile.ProxyName),
                plan.Files,
                touched,
                plan.Remove,
                progress,
                cancellationToken,
                plan.ExpectedHashes);
        }, cancellationToken);
    }

    private static InstallationResult Install(
        PackageInfo package,
        GameProfile profile,
        AppStore store,
        DlssNrEntry? dlssNr,
        IProgress<string>? progress,
        Func<ProxyConflict, ProxyConflictAction>? conflictResolver,
        IReadOnlyList<RuntimeDeployPlan> runtimes,
        CancellationToken cancellationToken)
    {
        ValidateProfile(profile);
        var gameDirectory = Path.GetFullPath(profile.InstallDirectory);
        var proxyName = NormalizeProxyName(profile.ProxyName);
        var managedProxyNames = DetectManagedProxyNames(profile);
        if (!Directory.Exists(gameDirectory))
            throw new DirectoryNotFoundException($"游戏目录不存在：{gameDirectory}");
        if (RuntimeService.HasStandaloneProxy(gameDirectory))
            throw new InvalidOperationException("该游戏已安装 SM86 独立代理，不能与 OptiScaler Core 混装。请先恢复或卸载独立代理。");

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
        var keepSidecarIni = RuntimeService.HasLayeredSidecar(gameDirectory);
        foreach (var source in packageFiles)
        {
            var relative = Path.GetRelativePath(package.RootDirectory, source);
            if (relative.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase) &&
                File.Exists(Path.Combine(gameDirectory, relative)))
                continue;
            // heokami-053 及更早的包带有 0.2.4 格式的 INI，不能覆盖正在使用的 0.4.x 配置
            if (keepSidecarIni && RuntimeService.IsSidecarIni(relative))
                continue;
            deploymentFiles[relative] = source;
        }
        deploymentFiles[proxyName] = package.OptiScalerPath;

        if (dlssNr is not null && File.Exists(dlssNr.StoredPath))
            deploymentFiles["nvngx_dlssnr.dll"] = dlssNr.StoredPath;

        // 运行库与 Core 同一次写入：要么全部成功，要么全部回滚，恢复备份也一次撤销
        var expectedHashes = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (dlssNr is not null)
            expectedHashes["nvngx_dlssnr.dll"] = dlssNr.Sha256;
        foreach (var plan in runtimes)
        {
            if (plan.BlockReason is not null)
                throw new InvalidOperationException($"{plan.Item.Name}：{plan.BlockReason}");
            foreach (var (relative, source) in plan.Files)
            {
                deploymentFiles[relative] = source;
                expectedHashes[relative] = plan.ExpectedHashes[relative];
            }
        }

        var touched = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { proxyName };
        foreach (var relative in deploymentFiles.Keys)
            touched.Add(relative);
        foreach (var managedProxyName in managedProxyNames)
            touched.Add(managedProxyName);

        var staleProxyNames = managedProxyNames
            .Where(name => !name.Equals(proxyName, StringComparison.OrdinalIgnoreCase))
            .Concat(runtimes.SelectMany(x => x.Remove))
            .ToList();
        touched.UnionWith(staleProxyNames);

        return ExecuteAtomicDeploy(
            gameDirectory,
            profile,
            store,
            package.Version,
            dlssNr?.FileVersion,
            proxyName,
            deploymentFiles,
            touched,
            staleProxyNames,
            progress,
            cancellationToken,
            expectedHashes);
    }

    private static InstallationResult ExecuteAtomicDeploy(
        string gameDirectory,
        GameProfile profile,
        AppStore store,
        string versionLabel,
        string? dlssNrVersion,
        string proxyName,
        Dictionary<string, string> deploymentFiles,
        HashSet<string> touched,
        List<string> staleFiles,
        IProgress<string>? progress,
        CancellationToken cancellationToken,
        IReadOnlyDictionary<string, string>? expectedHashes = null)
    {
        RetireFinishedBackups(profile, store);
        var backupDirectory = store.CreateBackupDirectory(profile.Id, versionLabel);
        var manifest = new BackupManifest
        {
            GameDirectory = gameDirectory,
            PackageVersion = versionLabel,
            DlssNrVersion = dlssNrVersion,
            ProxyName = proxyName,
            CreatedAt = DateTimeOffset.Now,
            Deduplicated = true
        };
        var stagingDirectory = Path.Combine(gameDirectory, $".DLSS5Manager-staging-{Guid.NewGuid():N}");
        var prevDeployed = profile.DeployedFiles ?? new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        int backedUpNew = 0;
        int dedupHits = 0;
        int skippedManaged = 0;

        try
        {
            progress?.Report($"正在校验并去重备份 {touched.Count} 个目标项...");
            foreach (var relative in touched.OrderBy(x => x, StringComparer.OrdinalIgnoreCase))
            {
                cancellationToken.ThrowIfCancellationRequested();
                var destination = Path.Combine(gameDirectory, relative);
                var exists = File.Exists(destination);
                var entry = new BackupEntry
                {
                    RelativePath = relative,
                    ExistedBefore = exists
                };

                if (exists)
                {
                    var sha256 = AppStore.ComputeFileSha256(destination);
                    var fileSize = new FileInfo(destination).Length;
                    entry.Sha256 = sha256;
                    entry.FileSize = fileSize;

                    var isIni = relative.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase);
                    var isPreviousManaged = prevDeployed.TryGetValue(relative, out var lastSha) &&
                        string.Equals(lastSha, sha256, StringComparison.OrdinalIgnoreCase);
                    entry.Kind = isIni ? "config" : (isPreviousManaged ? "managed" : "original");

                    var blobPath = store.GetBlobPath(sha256);
                    var blobAlreadyExisted = File.Exists(blobPath) && new FileInfo(blobPath).Length == fileSize;
                    if (!blobAlreadyExisted)
                    {
                        store.StoreBlob(destination, sha256);
                        backedUpNew++;
                    }
                    else
                    {
                        dedupHits++;
                    }

                    if (isPreviousManaged)
                        skippedManaged++;
                }

                manifest.Entries.Add(entry);
            }

            // 如果用户手动改过 OptiScaler.ini（它未在 deploymentFiles 中），单独检查是否需要记一份配置快照
            var iniRelative = "OptiScaler.ini";
            var iniPath = Path.Combine(gameDirectory, iniRelative);
            if (!touched.Contains(iniRelative) && File.Exists(iniPath))
            {
                var iniSha = AppStore.ComputeFileSha256(iniPath);
                var iniSize = new FileInfo(iniPath).Length;
                var blobExisted = File.Exists(store.GetBlobPath(iniSha));
                if (!blobExisted)
                {
                    store.StoreBlob(iniPath, iniSha);
                    backedUpNew++;
                }
                else
                {
                    dedupHits++;
                }
                manifest.Entries.Add(new BackupEntry
                {
                    RelativePath = iniRelative,
                    ExistedBefore = true,
                    Sha256 = iniSha,
                    FileSize = iniSize,
                    Kind = "config"
                });
            }

            WriteManifest(backupDirectory, manifest);

            progress?.Report("正在暂存并校验部署文件...");
            Directory.CreateDirectory(stagingDirectory);
            var newDeployed = new Dictionary<string, string>(prevDeployed, StringComparer.OrdinalIgnoreCase);
            foreach (var deployment in deploymentFiles)
            {
                cancellationToken.ThrowIfCancellationRequested();
                var stagedPath = Path.Combine(stagingDirectory, deployment.Key);
                Directory.CreateDirectory(Path.GetDirectoryName(stagedPath)!);
                File.Copy(deployment.Value, stagedPath, true);
                if (!File.Exists(stagedPath) || new FileInfo(stagedPath).Length != new FileInfo(deployment.Value).Length)
                    throw new IOException($"暂存文件校验失败：{deployment.Key}");
                var stagedSha = AppStore.ComputeFileSha256(stagedPath);
                if (expectedHashes is not null && expectedHashes.TryGetValue(deployment.Key, out var expected) &&
                    !string.Equals(expected, stagedSha, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"{deployment.Key} 的 SHA-256 与入库记录不符，未写入游戏目录。");
                newDeployed[deployment.Key] = stagedSha;
            }

            progress?.Report("正在原子写入目标目录...");
            foreach (var deployment in deploymentFiles)
            {
                var stagedPath = Path.Combine(stagingDirectory, deployment.Key);
                var destination = Path.Combine(gameDirectory, deployment.Key);
                Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
                File.Move(stagedPath, destination, true);
            }

            foreach (var staleFile in staleFiles)
            {
                newDeployed.Remove(staleFile);
                var stalePath = Path.Combine(gameDirectory, staleFile);
                if (!File.Exists(stalePath))
                    continue;

                File.Delete(stalePath);
                progress?.Report($"已清理旧版文件：{staleFile}");
            }

            progress?.Report(
                $"完成（写入 {deploymentFiles.Count} 项，新存实体 {backedUpNew} 个，Hash 复用跳过复制 {dedupHits} 个）。");

            return new InstallationResult
            {
                InstalledVersion = profile.InstalledVersion ?? versionLabel,
                InstalledDlssNrVersion = dlssNrVersion,
                InstalledProxyName = proxyName,
                BackupPath = backupDirectory,
                FilesCopied = deploymentFiles.Count,
                BackedUpNewFiles = backedUpNew,
                DeduplicatedHits = dedupHits,
                SkippedManagedFiles = skippedManaged,
                DeployedFiles = newDeployed
            };
        }
        catch
        {
            try
            {
                RestoreManifest(manifest, store);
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
                    // Preserve original rollback failure.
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

    /// <summary>
    /// 目录里已经没有受管文件，说明上一轮安装已卸载或恢复，新安装要以现在的文件为基线。
    /// 沿用旧快照的话，卸载会删掉用户在两次安装之间自己放进来的同名文件。
    /// </summary>
    private static void RetireFinishedBackups(GameProfile profile, AppStore store)
    {
        var hasDeployed = profile.DeployedFiles is not null &&
            profile.DeployedFiles.Keys.Any(x => !x.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase));
        if (hasDeployed || DetectManagedProxyNames(profile).Count > 0)
            return;

        foreach (var candidate in LoadBackupManifests(profile, store).Where(x => !x.Manifest.Retired))
        {
            candidate.Manifest.Retired = true;
            WriteManifest(Path.GetDirectoryName(candidate.ManifestPath)!, candidate.Manifest);
        }
    }

    public static Task RestoreAsync(GameProfile profile, AppStore store, IProgress<string>? progress = null)
    {
        return Task.Run(() =>
        {
            var manifest = LoadLatestManifest(profile);
            progress?.Report("正在恢复最近一次安装前的文件...");
            RestoreManifest(manifest, store);
            ReconcileDeployedFiles(profile, manifest);
            progress?.Report("恢复完成。");
        });
    }

    // 恢复后磁盘上是快照里的旧文件，部署记录必须同步，否则后续会把它们误判为用户文件或残留
    private static void ReconcileDeployedFiles(GameProfile profile, BackupManifest manifest)
    {
        foreach (var entry in manifest.Entries)
        {
            if (entry.ExistedBefore && entry.Kind == "managed" && !string.IsNullOrWhiteSpace(entry.Sha256))
                profile.DeployedFiles[entry.RelativePath] = entry.Sha256;
            else if (!entry.ExistedBefore || entry.Kind != "config")
                profile.DeployedFiles.Remove(entry.RelativePath);
        }
    }

    public static Task UninstallAsync(GameProfile profile, AppStore store, IProgress<string>? progress = null)
    {
        return Task.Run(() =>
        {
            var candidates = LoadBackupManifests(profile, store).Where(x => !x.Manifest.Retired).ToList();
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

            progress?.Report($"正在卸载 OptiScaler，并恢复 {uninstallManifest.Entries.Count} 个初始记录...");
            RestoreManifest(uninstallManifest, store);

            var restoredPaths = new HashSet<string>(originalEntries.Keys, StringComparer.OrdinalIgnoreCase);
            foreach (var proxyName in DetectManagedProxyNames(profile))
            {
                if (restoredPaths.Contains(proxyName))
                    continue;

                var proxyPath = Path.Combine(profile.InstallDirectory, proxyName);
                if (File.Exists(proxyPath) && IsOptiScalerProxy(proxyPath))
                    File.Delete(proxyPath);
            }

            // 清理已记录为管理器自行部署、但在初始基线之前不存在的残留文件
            if (profile.DeployedFiles is not null)
            {
                foreach (var (relative, deployedSha) in profile.DeployedFiles)
                {
                    if (restoredPaths.Contains(relative) || relative.Equals("OptiScaler.ini", StringComparison.OrdinalIgnoreCase))
                        continue;
                    var path = Path.Combine(profile.InstallDirectory, relative);
                    // 没有基线可恢复时，只删除仍与部署记录一致的文件，不碰用户后来替换的内容
                    if (File.Exists(path) && string.Equals(
                            AppStore.ComputeFileSha256(path), deployedSha, StringComparison.OrdinalIgnoreCase))
                        File.Delete(path);
                }
            }

            progress?.Report("卸载完成，游戏记录和管理器备份仍会保留。");
        });
    }

    public static Task<(int RemovedSnapshots, int RemovedBlobs, long FreedBytes)> PruneBackupsAsync(
        GameProfile profile,
        AppStore store,
        IEnumerable<GameProfile> allGames,
        IProgress<string>? progress = null)
    {
        return Task.Run(() =>
        {
            var candidates = LoadBackupManifests(profile, store);
            int removedSnapshots = 0;
            if (candidates.Count > 2)
            {
                // 保留最后 1 份（供恢复最近一次操作），以及每个相对路径首次出现的快照：
                // 运行库可能在后续操作中才首次覆盖某个文件，只留第 1 份会丢掉它的原始基线
                var keepSet = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { candidates[^1].ManifestPath };
                if (!string.IsNullOrWhiteSpace(profile.LastBackupPath))
                    keepSet.Add(AppStore.ManifestPath(profile.LastBackupPath));
                var seenPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                // 已结束的安装周期不再参与卸载，不能让它占掉当前周期的原始基线
                foreach (var candidate in candidates.Where(x => !x.Manifest.Retired))
                {
                    // 必须遍历全部条目，不能用会短路的 Any
                    if (candidate.Manifest.Entries.Count(entry => seenPaths.Add(entry.RelativePath)) > 0)
                        keepSet.Add(candidate.ManifestPath);
                }

                foreach (var candidate in candidates)
                {
                    if (keepSet.Contains(candidate.ManifestPath))
                        continue;

                    var dir = Path.GetDirectoryName(candidate.ManifestPath);
                    if (!string.IsNullOrWhiteSpace(dir) && Directory.Exists(dir))
                    {
                        Directory.Delete(dir, true);
                        removedSnapshots++;
                    }
                }
            }

            var (removedBlobs, freedBytes) = GarbageCollectBlobs(store, allGames);
            progress?.Report($"备份整理完成：清理 {removedSnapshots} 个中间快照，回收 {removedBlobs} 个孤立文件（释放 {freedBytes / 1048576.0:F2} MB）。");
            return (removedSnapshots, removedBlobs, freedBytes);
        });
    }

    public static (int RemovedBlobs, long FreedBytes) GarbageCollectBlobs(AppStore store, IEnumerable<GameProfile> allGames)
    {
        if (!Directory.Exists(store.BackupBlobsDirectory))
            return (0, 0);

        var referenced = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var game in allGames)
        {
            foreach (var candidate in LoadBackupManifests(game, store))
            {
                foreach (var entry in candidate.Manifest.Entries)
                {
                    if (!string.IsNullOrWhiteSpace(entry.Sha256))
                        referenced.Add(entry.Sha256);
                }
            }
        }

        int removed = 0;
        long freed = 0;
        foreach (var blob in Directory.EnumerateFiles(store.BackupBlobsDirectory, "*", SearchOption.AllDirectories))
        {
            var hash = Path.GetFileName(blob);
            if (referenced.Contains(hash))
                continue;

            try
            {
                freed += new FileInfo(blob).Length;
                File.Delete(blob);
                removed++;
            }
            catch
            {
                // Ignore transient file locks.
            }
        }

        return (removed, freed);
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
                // Ignore incomplete backups.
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

    private static void RestoreManifest(BackupManifest manifest, AppStore store)
    {
        foreach (var entry in manifest.Entries.OrderByDescending(x => x.RelativePath.Length))
        {
            var destination = Path.Combine(manifest.GameDirectory, entry.RelativePath);
            if (entry.ExistedBefore)
            {
                string? sourceFile = null;
                if (!string.IsNullOrWhiteSpace(entry.Sha256))
                {
                    var blob = store.GetBlobPath(entry.Sha256);
                    if (File.Exists(blob))
                        sourceFile = blob;
                }
                if (sourceFile is null && !string.IsNullOrWhiteSpace(entry.BackupFile) && File.Exists(entry.BackupFile))
                {
                    sourceFile = entry.BackupFile;
                }

                if (sourceFile is not null)
                {
                    // 内容未变则跳过：游戏运行时被占用的 DLL 不会让回滚本身失败
                    if (!string.IsNullOrWhiteSpace(entry.Sha256) && File.Exists(destination) && string.Equals(
                            AppStore.ComputeFileSha256(destination), entry.Sha256, StringComparison.OrdinalIgnoreCase))
                        continue;
                    Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
                    File.Copy(sourceFile, destination, true);
                }
            }
            else if (File.Exists(destination))
            {
                File.Delete(destination);
            }
        }
    }

    private sealed record BackupCandidate(string ManifestPath, BackupManifest Manifest);
}
