using System.Diagnostics;
using System.IO.Compression;

namespace DLSS5Manager;

public static class LibraryService
{
    public static Task<CorePackageEntry> ImportCoreAsync(
        AppStore store,
        PackageInfo package,
        string sourceLabel,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() =>
        {
            var index = store.LoadLibrary();
            var sha256 = string.IsNullOrWhiteSpace(package.OptiScalerSha256)
                ? AppStore.ComputeFileSha256(package.OptiScalerPath)
                : package.OptiScalerSha256;
            var id = $"{AppStore.SanitizeName(package.Version)}_{sha256[..8]}";
            var targetDir = Path.Combine(store.CoresDirectory, id);

            var existing = index.Cores.FirstOrDefault(x =>
                string.Equals(x.Id, id, StringComparison.OrdinalIgnoreCase));
            var alreadyStored = existing is not null &&
                Directory.Exists(existing.StoredDirectory) &&
                File.Exists(Path.Combine(existing.StoredDirectory, "OptiScaler.dll")) &&
                File.Exists(Path.Combine(existing.StoredDirectory, "nvngx.dll_dlssnr.dll"));

            long totalBytes = 0;
            if (!alreadyStored)
            {
                if (Directory.Exists(targetDir))
                    Directory.Delete(targetDir, true);
                Directory.CreateDirectory(targetDir);

                var sourceFull = Path.GetFullPath(package.RootDirectory);
                foreach (var srcFile in Directory.EnumerateFiles(sourceFull, "*", SearchOption.AllDirectories))
                {
                    cancellationToken.ThrowIfCancellationRequested();
                    var fileName = Path.GetFileName(srcFile);
                    var ext = Path.GetExtension(fileName);
                    if (fileName.Equals(".extracted", StringComparison.OrdinalIgnoreCase) ||
                        ext.Equals(".pdb", StringComparison.OrdinalIgnoreCase) ||
                        ext.Equals(".lib", StringComparison.OrdinalIgnoreCase) ||
                        ext.Equals(".exp", StringComparison.OrdinalIgnoreCase))
                        continue;

                    var relative = Path.GetRelativePath(sourceFull, srcFile);
                    var destFile = Path.Combine(targetDir, relative);
                    Directory.CreateDirectory(Path.GetDirectoryName(destFile)!);
                    File.Copy(srcFile, destFile, true);
                    totalBytes += new FileInfo(destFile).Length;
                }
            }
            else
            {
                totalBytes = existing!.TotalSizeBytes;
                if (totalBytes <= 0 && Directory.Exists(existing.StoredDirectory))
                {
                    totalBytes = Directory.EnumerateFiles(existing.StoredDirectory, "*", SearchOption.AllDirectories)
                        .Sum(f => new FileInfo(f).Length);
                }
            }

            var entry = new CorePackageEntry
            {
                Id = id,
                Version = package.Version,
                OptiScalerSha256 = sha256,
                StoredDirectory = alreadyStored ? existing!.StoredDirectory : targetDir,
                SourceLabel = sourceLabel,
                ImportedAtUtc = DateTimeOffset.UtcNow,
                TotalSizeBytes = totalBytes,
                HasManifest = package.HasManifest,
                IncludesOptiScalerIni = package.IncludesOptiScalerIni,
                IncludesD3D12Core = package.IncludesD3D12Core,
                IncludesFfx = package.IncludesFfx,
                IncludesXeSS = package.IncludesXeSS,
                IncludesStreamline = package.IncludesStreamline,
                Warnings = package.Warnings.ToList()
            };

            index.Cores.RemoveAll(x => string.Equals(x.Id, id, StringComparison.OrdinalIgnoreCase));
            index.Cores.Insert(0, entry);
            PruneMissingCores(index);
            store.SaveLibrary(index);
            return entry;
        }, cancellationToken);
    }

    public static PackageInfo ToPackageInfo(CorePackageEntry entry)
    {
        var loaded = PackageService.LoadFromDirectory(entry.StoredDirectory, $"{entry.SourceLabel} · 托管核心库");
        return new PackageInfo
        {
            Id = entry.Id,
            RootDirectory = loaded.RootDirectory,
            OptiScalerPath = loaded.OptiScalerPath,
            Version = loaded.Version,
            OptiScalerSha256 = loaded.OptiScalerSha256,
            Source = $"{entry.SourceLabel} · {entry.StoredDirectory}",
            HasManifest = loaded.HasManifest,
            IncludesOptiScalerIni = loaded.IncludesOptiScalerIni,
            IncludesD3D12Core = loaded.IncludesD3D12Core,
            IncludesFfx = loaded.IncludesFfx,
            IncludesXeSS = loaded.IncludesXeSS,
            IncludesStreamline = loaded.IncludesStreamline,
            Warnings = loaded.Warnings
        };
    }

    public static List<CorePackageEntry> GetCores(AppStore store)
    {
        var index = store.LoadLibrary();
        if (PruneMissingCores(index))
            store.SaveLibrary(index);
        return index.Cores
            .OrderByDescending(x => x.ImportedAtUtc)
            .ToList();
    }

    public static void DeleteCore(AppStore store, string coreId)
    {
        var index = store.LoadLibrary();
        var target = index.Cores.FirstOrDefault(x => string.Equals(x.Id, coreId, StringComparison.OrdinalIgnoreCase));
        if (target is null)
            return;

        index.Cores.Remove(target);
        store.SaveLibrary(index);

        if (!string.IsNullOrWhiteSpace(target.StoredDirectory) && Directory.Exists(target.StoredDirectory))
        {
            try
            {
                Directory.Delete(target.StoredDirectory, true);
            }
            catch
            {
                // Ignore transient file locks during cleanup.
            }
        }
    }

    public static List<DlssNrEntry> GetDlssNrs(AppStore store)
    {
        var index = store.LoadLibrary();
        if (PruneMissingDlssNrs(index))
            store.SaveLibrary(index);
        return index.DlssNrs
            .OrderByDescending(x => x.ImportedAtUtc)
            .ToList();
    }

    public static Task<DlssNrEntry> ImportDlssNrAsync(
        AppStore store,
        string sourcePath,
        string sourceLabel,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() =>
        {
            cancellationToken.ThrowIfCancellationRequested();
            if (!File.Exists(sourcePath))
                throw new FileNotFoundException("找不到指定的 nvngx_dlssnr.dll 文件。", sourcePath);

            var fullPath = Path.GetFullPath(sourcePath);
            var info = FileVersionInfo.GetVersionInfo(fullPath);
            var fileVersion = NormalizeVersionString(info.FileVersion, info.ProductVersion);
            var productVersion = (info.ProductVersion ?? string.Empty).Trim();
            var sha256 = AppStore.ComputeFileSha256(fullPath);
            var fileSize = new FileInfo(fullPath).Length;
            var id = $"{AppStore.SanitizeName(fileVersion)}_{sha256[..8]}";

            var index = store.LoadLibrary();
            var existing = index.DlssNrs.FirstOrDefault(x =>
                string.Equals(x.Sha256, sha256, StringComparison.OrdinalIgnoreCase) &&
                File.Exists(x.StoredPath));
            if (existing is not null)
                return existing;

            var targetDir = Path.Combine(store.DlssNrDirectory, id);
            Directory.CreateDirectory(targetDir);
            var destPath = Path.Combine(targetDir, "nvngx_dlssnr.dll");
            File.Copy(fullPath, destPath, true);

            var entry = new DlssNrEntry
            {
                Id = id,
                FileVersion = fileVersion,
                ProductVersion = string.IsNullOrWhiteSpace(productVersion) ? fileVersion : productVersion,
                Sha256 = sha256,
                FileSize = fileSize,
                StoredPath = destPath,
                SourceLabel = sourceLabel,
                OriginalPath = fullPath,
                ImportedAtUtc = DateTimeOffset.UtcNow
            };

            index.DlssNrs.RemoveAll(x => string.Equals(x.Id, id, StringComparison.OrdinalIgnoreCase));
            index.DlssNrs.Insert(0, entry);
            PruneMissingDlssNrs(index);
            store.SaveLibrary(index);
            return entry;
        }, cancellationToken);
    }

    public static void DeleteDlssNr(AppStore store, string dlssNrId)
    {
        var index = store.LoadLibrary();
        var target = index.DlssNrs.FirstOrDefault(x => string.Equals(x.Id, dlssNrId, StringComparison.OrdinalIgnoreCase));
        if (target is null)
            return;

        index.DlssNrs.Remove(target);
        store.SaveLibrary(index);

        var parent = Path.GetDirectoryName(target.StoredPath);
        if (!string.IsNullOrWhiteSpace(parent) && Directory.Exists(parent))
        {
            try
            {
                Directory.Delete(parent, true);
            }
            catch
            {
                // Ignore transient locks.
            }
        }
    }

    public static Task<List<DiscoveredDlssNrFile>> ScanSystemDlssNrAsync(
        AppStore store,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() =>
        {
            var importedHashes = GetDlssNrs(store)
                .Select(x => x.Sha256)
                .ToHashSet(StringComparer.OrdinalIgnoreCase);

            var results = new Dictionary<string, DiscoveredDlssNrFile>(StringComparer.OrdinalIgnoreCase);
            void ProbeFile(string path, string kind)
            {
                try
                {
                    if (!File.Exists(path))
                        return;
                    var sha = AppStore.ComputeFileSha256(path);
                    if (results.ContainsKey(sha))
                        return;

                    var info = FileVersionInfo.GetVersionInfo(path);
                    var fi = new FileInfo(path);
                    results[sha] = new DiscoveredDlssNrFile
                    {
                        Path = path,
                        FileVersion = NormalizeVersionString(info.FileVersion, info.ProductVersion),
                        ProductVersion = (info.ProductVersion ?? string.Empty).Trim(),
                        Sha256 = sha,
                        FileSize = fi.Length,
                        LastWriteTimeUtc = fi.LastWriteTimeUtc,
                        SourceKind = kind,
                        AlreadyImported = importedHashes.Contains(sha)
                    };
                }
                catch
                {
                    // Skip unreadable files.
                }
            }

            // 1. NVIDIA DriverStore
            var driverRepo = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.Windows),
                "System32", "DriverStore", "FileRepository");
            if (Directory.Exists(driverRepo))
            {
                try
                {
                    foreach (var nvDir in Directory.EnumerateDirectories(driverRepo, "nv*"))
                    {
                        cancellationToken.ThrowIfCancellationRequested();
                        try
                        {
                            foreach (var file in Directory.EnumerateFiles(nvDir, "nvngx_dlssnr.dll", SearchOption.AllDirectories))
                                ProbeFile(file, "NVIDIA 驱动库 (DriverStore)");
                        }
                        catch
                        {
                            // Ignore individual driver folder access issues.
                        }
                    }
                }
                catch
                {
                    // Ignore DriverStore access error.
                }
            }

            // 2. NVIDIA NGX cache / models
            var ngxRoot = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
                "NVIDIA", "NGX");
            if (Directory.Exists(ngxRoot))
            {
                try
                {
                    foreach (var file in Directory.EnumerateFiles(ngxRoot, "nvngx_dlssnr.dll", SearchOption.AllDirectories))
                    {
                        cancellationToken.ThrowIfCancellationRequested();
                        ProbeFile(file, "NVIDIA NGX 缓存");
                    }
                }
                catch
                {
                    // Ignore NGX folder errors.
                }
            }

            // 3. Manager directory / adjacent workspace
            foreach (var dir in new[] { AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                try
                {
                    if (!Directory.Exists(dir))
                        continue;
                    var direct = Path.Combine(dir, "nvngx_dlssnr.dll");
                    ProbeFile(direct, "本地目录");
                }
                catch
                {
                    // Ignore.
                }
            }

            return results.Values
                .OrderByDescending(x => x.LastWriteTimeUtc)
                .ToList();
        }, cancellationToken);
    }

    public static string? FindLocalWorkspaceCoreRoot()
    {
        var probes = new List<string>();
        var current = new DirectoryInfo(AppContext.BaseDirectory);
        for (var i = 0; i < 6 && current is not null; i++)
        {
            probes.Add(Path.Combine(current.FullName, "x64", "Release", "a"));
            probes.Add(Path.Combine(current.FullName, "release", "core"));
            current = current.Parent;
        }

        // Also check common workspace root from current working directory
        var cwd = Directory.GetCurrentDirectory();
        probes.Add(Path.Combine(cwd, "x64", "Release", "a"));
        probes.Add(Path.Combine(cwd, "OptiScaler-dlssnr-mfg", "x64", "Release", "a"));

        foreach (var probe in probes.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            if (!Directory.Exists(probe))
                continue;
            if (File.Exists(Path.Combine(probe, "OptiScaler.dll")) &&
                File.Exists(Path.Combine(probe, "nvngx.dll_dlssnr.dll")))
                return probe;
        }

        return null;
    }

    public static async Task LaunchSelfUpdateAsync(
        ReleaseUpdateInfo release,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(release.ManagerDownloadUrl))
            throw new InvalidOperationException("当前 Release 没有包含 DLSS5Manager 安装包资产。");

        var zipPath = await PackageService.DownloadAssetToDownloadsAsync(
            release.ManagerAssetName ?? "DLSS5Manager-latest.zip",
            release.ManagerDownloadUrl,
            release.ManagerAssetSize,
            release.ManagerAssetSha256,
            progress,
            cancellationToken);

        progress?.Report("正在解压管理器更新包...");
        var stageRoot = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "DLSS5Manager", "self-update", Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(stageRoot);
        ZipFile.ExtractToDirectory(zipPath, stageRoot, true);

        var sourceRoot = FindManagerPayloadRoot(stageRoot)
            ?? throw new InvalidOperationException("下载的更新包中未找到 DLSS5Manager.exe 与 web/index.html。");

        var targetDir = Path.GetFullPath(AppContext.BaseDirectory).TrimEnd(Path.DirectorySeparatorChar);
        var targetExe = Path.Combine(targetDir, "DLSS5Manager.exe");
        var scriptPath = Path.Combine(Path.GetTempPath(), $"dlss5manager-update-{Guid.NewGuid():N}.ps1");
        var pid = Environment.ProcessId;

        var script = $$"""
$ErrorActionPreference = 'Stop'
$targetPid = {{pid}}
for ($i = 0; $i -lt 60; $i++) {
    if (-not (Get-Process -Id $targetPid -ErrorAction SilentlyContinue)) { break }
    Start-Sleep -Milliseconds 250
}
$src = '{{sourceRoot.Replace("'", "''")}}'
$dst = '{{targetDir.Replace("'", "''")}}'
$stageRoot = '{{stageRoot.Replace("'", "''")}}'
$exe = '{{targetExe.Replace("'", "''")}}'
Copy-Item -Path (Join-Path $src '*') -Destination $dst -Recurse -Force
if (Test-Path -LiteralPath $exe) {
    Start-Process -FilePath $exe -WorkingDirectory $dst
}
if (Test-Path -LiteralPath $stageRoot) {
    Remove-Item -LiteralPath $stageRoot -Recurse -Force -ErrorAction SilentlyContinue
}
Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue
""";
        File.WriteAllText(scriptPath, script, System.Text.Encoding.UTF8);

        progress?.Report("正在重启并完成 DLSS5Manager 升级...");
        Process.Start(new ProcessStartInfo
        {
            FileName = "powershell.exe",
            Arguments = $"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"{scriptPath}\"",
            UseShellExecute = false,
            CreateNoWindow = true
        });
    }

    private static string? FindManagerPayloadRoot(string directory)
    {
        var candidates = Directory.EnumerateFiles(directory, "DLSS5Manager.exe", SearchOption.AllDirectories)
            .Select(Path.GetDirectoryName)
            .Where(d => d is not null)
            .Select(d => d!)
            .OrderBy(d => d.Length);

        foreach (var dir in candidates)
        {
            if (File.Exists(Path.Combine(dir, "web", "index.html")))
                return dir;
        }
        return candidates.FirstOrDefault();
    }

    private static bool PruneMissingCores(LibraryIndex index)
    {
        var before = index.Cores.Count;
        index.Cores.RemoveAll(x =>
            string.IsNullOrWhiteSpace(x.StoredDirectory) ||
            !File.Exists(Path.Combine(x.StoredDirectory, "OptiScaler.dll")) ||
            !File.Exists(Path.Combine(x.StoredDirectory, "nvngx.dll_dlssnr.dll")));
        return index.Cores.Count != before;
    }

    private static bool PruneMissingDlssNrs(LibraryIndex index)
    {
        var before = index.DlssNrs.Count;
        index.DlssNrs.RemoveAll(x => string.IsNullOrWhiteSpace(x.StoredPath) || !File.Exists(x.StoredPath));
        return index.DlssNrs.Count != before;
    }

    private static string NormalizeVersionString(string? fileVersion, string? productVersion)
    {
        var candidate = !string.IsNullOrWhiteSpace(fileVersion) ? fileVersion : productVersion;
        if (string.IsNullOrWhiteSpace(candidate))
            return "unknown";
        return candidate.Trim().Replace(',', '.').Replace(" ", "");
    }
}
