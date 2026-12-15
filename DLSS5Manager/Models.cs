using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace DLSS5Manager;

public static class ManagerVersionInfo
{
    public static string Current
    {
        get
        {
            var info = Assembly.GetExecutingAssembly()
                .GetCustomAttribute<AssemblyInformationalVersionAttribute>()
                ?.InformationalVersion;
            if (!string.IsNullOrWhiteSpace(info))
            {
                var plusIndex = info.IndexOf('+');
                return plusIndex > 0 ? info[..plusIndex] : info;
            }

            return Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "1.2.3";
        }
    }
}

public sealed class ManagerSettings
{
    public List<GameProfile> Games { get; set; } = [];
    public string? LastPackagePath { get; set; }
    public string? SelectedCoreId { get; set; }
    public string? SelectedDlssNrId { get; set; }
    public string GitHubApiUrl { get; set; } = "https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases?per_page=20";

    // 联网设置，取值与校验见 NetworkConfig
    public string ProxyMode { get; set; } = NetworkConfig.SystemProxy;
    public string ProxyUrl { get; set; } = string.Empty;
    public string GitHubMirror { get; set; } = string.Empty;
}

public sealed class GameProfile
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N");
    public string Name { get; set; } = "未命名游戏";
    public string GameExePath { get; set; } = string.Empty;
    public string InstallDirectory { get; set; } = string.Empty;
    public string ProxyName { get; set; } = "dxgi.dll";
    public string? ManagedProxyName { get; set; }
    public string? InstalledVersion { get; set; }
    public string? LastBackupPath { get; set; }
    public DateTimeOffset? LastUpdatedUtc { get; set; }

    // 记录上一次由管理器写入游戏目录的文件指纹（相对路径 -> SHA-256），更新时避免把旧版 OptiScaler 文件重复当作原版备份
    public Dictionary<string, string> DeployedFiles { get; set; } = new(StringComparer.OrdinalIgnoreCase);

    [JsonIgnore]
    public string DisplayPath => string.IsNullOrWhiteSpace(GameExePath) ? InstallDirectory : GameExePath;

    // 游戏目录不可写，需要管理员权限
    [JsonIgnore]
    public bool NeedsElevation { get; set; }

    // 检测到的反作弊组件名，没有则为空
    [JsonIgnore]
    public string? AntiCheat { get; set; }

    [JsonIgnore]
    public string? InstalledDlssNrVersion { get; set; }

    [JsonIgnore]
    public string? InstalledDlssNrSha256 { get; set; }

    [JsonIgnore]
    public BackupStats? BackupStats { get; set; }
}

public sealed record GameExecutableCandidate(string Path, string Kind)
{
    public string DisplayName => $"{System.IO.Path.GetFileName(Path)} · {Kind}\n{Path}";
}

public enum ProxyConflictAction
{
    BackupAndContinue,
    ChangeProxyName,
    Cancel
}

public sealed record ProxyConflict(string Path, string OriginalFilename, string ProductName);

public sealed class PackageInfo
{
    public string Id { get; init; } = string.Empty;
    public required string RootDirectory { get; init; }
    public required string OptiScalerPath { get; init; }
    public required string Version { get; init; }
    public string OptiScalerSha256 { get; init; } = string.Empty;
    public string Source { get; init; } = string.Empty;
    public bool HasManifest { get; init; }
    public bool IncludesOptiScalerIni { get; init; }
    public bool IncludesD3D12Core { get; init; }
    public bool IncludesFfx { get; init; }
    public bool IncludesXeSS { get; init; }
    public bool IncludesStreamline { get; init; }
    public IReadOnlyList<string> Warnings { get; init; } = [];
    public string DisplayName => $"OptiScaler {Version}";
}

public sealed class CorePackageEntry
{
    public string Id { get; set; } = string.Empty;
    public string Version { get; set; } = string.Empty;
    public string OptiScalerSha256 { get; set; } = string.Empty;
    public string StoredDirectory { get; set; } = string.Empty;
    public string SourceLabel { get; set; } = string.Empty;
    public DateTimeOffset ImportedAtUtc { get; set; }
    public long TotalSizeBytes { get; set; }
    public bool HasManifest { get; set; }
    public bool IncludesOptiScalerIni { get; set; }
    public bool IncludesD3D12Core { get; set; }
    public bool IncludesFfx { get; set; }
    public bool IncludesXeSS { get; set; }
    public bool IncludesStreamline { get; set; }
    public List<string> Warnings { get; set; } = [];
}

public sealed class DlssNrEntry
{
    public string Id { get; set; } = string.Empty;
    public string FileVersion { get; set; } = string.Empty;
    public string ProductVersion { get; set; } = string.Empty;
    public string Sha256 { get; set; } = string.Empty;
    public long FileSize { get; set; }
    public string StoredPath { get; set; } = string.Empty;
    public string SourceLabel { get; set; } = string.Empty;
    public string? OriginalPath { get; set; }
    public DateTimeOffset ImportedAtUtc { get; set; }
}

public sealed class DiscoveredDlssNrFile
{
    public required string Path { get; init; }
    public required string FileVersion { get; init; }
    public required string ProductVersion { get; init; }
    public required string Sha256 { get; init; }
    public long FileSize { get; init; }
    public DateTimeOffset LastWriteTimeUtc { get; init; }
    public required string SourceKind { get; init; }
    public bool AlreadyImported { get; init; }
}

public sealed class LibraryIndex
{
    public List<CorePackageEntry> Cores { get; set; } = [];
    public List<DlssNrEntry> DlssNrs { get; set; } = [];
}

public sealed class ReleaseUpdateInfo
{
    public required string TagName { get; init; }
    public required string ReleaseName { get; init; }
    public string? CoreReleaseNotes { get; init; }
    public string? ManagerReleaseNotes { get; init; }
    public DateTimeOffset? PublishedAt { get; init; }
    public string? HtmlUrl { get; init; }
    public string? CoreAssetName { get; init; }
    public string? CoreDownloadUrl { get; init; }
    public long CoreAssetSize { get; init; }
    public string? CoreAssetSha256 { get; init; }
    public string? RemoteCoreVersion { get; init; }
    public string? ManagerAssetName { get; init; }
    public string? ManagerDownloadUrl { get; init; }
    public long ManagerAssetSize { get; init; }
    public string? ManagerAssetSha256 { get; init; }
    public string? RemoteManagerVersion { get; init; }
    public bool HasManagerUpdate { get; init; }
}

public sealed class BackupManifest
{
    public string GameDirectory { get; set; } = string.Empty;
    public string PackageVersion { get; set; } = string.Empty;
    public string? DlssNrVersion { get; set; }
    public string ProxyName { get; set; } = string.Empty;
    public DateTimeOffset CreatedAt { get; set; }
    public bool RollbackRequired { get; set; }

    // 这一轮安装已经卸载或恢复。快照保留备查，但不再作为卸载基线
    public bool Retired { get; set; }
    public bool Deduplicated { get; set; }
    public List<BackupEntry> Entries { get; set; } = [];
}

public sealed class BackupEntry
{
    public string RelativePath { get; set; } = string.Empty;
    public bool ExistedBefore { get; set; }
    public string? BackupFile { get; set; }
    public string? Sha256 { get; set; }
    public long? FileSize { get; set; }
    public string Kind { get; set; } = "original";
}

public sealed class BackupStats
{
    public int SnapshotCount { get; set; }
    public int UniqueBlobCount { get; set; }
    public long LogicalBytes { get; set; }
    public long PhysicalBytes { get; set; }
}

public sealed class InstallationResult
{
    public required string InstalledVersion { get; init; }
    public string? InstalledDlssNrVersion { get; init; }
    public required string InstalledProxyName { get; init; }
    public required string BackupPath { get; init; }
    public int FilesCopied { get; init; }
    public int BackedUpNewFiles { get; init; }
    public int DeduplicatedHits { get; init; }
    public int SkippedManagedFiles { get; init; }
    public Dictionary<string, string> DeployedFiles { get; init; } = new(StringComparer.OrdinalIgnoreCase);
}

public sealed class AppStore
{
    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true,
        PropertyNameCaseInsensitive = true
    };

    public AppStore(string? customDataDirectory = null)
    {
        DataDirectory = string.IsNullOrWhiteSpace(customDataDirectory)
            ? Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "DLSS5Manager")
            : Path.GetFullPath(customDataDirectory);
    }

    public string DataDirectory { get; }

    public string SettingsPath => Path.Combine(DataDirectory, "settings.json");
    public string LibraryIndexPath => Path.Combine(DataDirectory, "library.json");
    public string CoresDirectory => Path.Combine(DataDirectory, "cores");
    public string DlssNrDirectory => Path.Combine(DataDirectory, "dlssnr");
    public string BackupBlobsDirectory => Path.Combine(DataDirectory, "backup-blobs");

    public ManagerSettings Load()
    {
        if (!File.Exists(SettingsPath))
            return new ManagerSettings();

        try
        {
            var json = File.ReadAllText(SettingsPath);
            var result = JsonSerializer.Deserialize<ManagerSettings>(json, JsonOptions) ?? new ManagerSettings();
            result.Games ??= [];
            foreach (var game in result.Games)
                game.DeployedFiles ??= new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            result.GitHubApiUrl = string.IsNullOrWhiteSpace(result.GitHubApiUrl)
                ? "https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases?per_page=20"
                : result.GitHubApiUrl;
            return result;
        }
        catch
        {
            return new ManagerSettings();
        }
    }

    public void Save(ManagerSettings settings)
    {
        Directory.CreateDirectory(DataDirectory);
        var tempPath = SettingsPath + ".tmp";
        var json = JsonSerializer.Serialize(settings, JsonOptions);
        File.WriteAllText(tempPath, json);
        File.Move(tempPath, SettingsPath, true);
    }

    public LibraryIndex LoadLibrary()
    {
        if (!File.Exists(LibraryIndexPath))
            return new LibraryIndex();

        try
        {
            var json = File.ReadAllText(LibraryIndexPath);
            var index = JsonSerializer.Deserialize<LibraryIndex>(json, JsonOptions) ?? new LibraryIndex();
            index.Cores ??= [];
            index.DlssNrs ??= [];
            return index;
        }
        catch
        {
            return new LibraryIndex();
        }
    }

    public void SaveLibrary(LibraryIndex index)
    {
        Directory.CreateDirectory(DataDirectory);
        var tempPath = LibraryIndexPath + ".tmp";
        var json = JsonSerializer.Serialize(index, JsonOptions);
        File.WriteAllText(tempPath, json);
        File.Move(tempPath, LibraryIndexPath, true);
    }

    public string CreateBackupDirectory(string profileId, string version)
    {
        var safeVersion = SanitizeName(version);
        var directory = Path.Combine(DataDirectory, "backups", profileId, $"{DateTime.Now:yyyyMMdd-HHmmssfff}-{safeVersion}");
        Directory.CreateDirectory(directory);
        return directory;
    }

    public string GetBlobPath(string sha256)
    {
        var lower = sha256.ToLowerInvariant();
        return Path.Combine(BackupBlobsDirectory, lower[..2], lower);
    }

    public string StoreBlob(string sourceFilePath, string sha256)
    {
        var blobPath = GetBlobPath(sha256);
        if (File.Exists(blobPath))
        {
            var existingSize = new FileInfo(blobPath).Length;
            var sourceSize = new FileInfo(sourceFilePath).Length;
            if (existingSize == sourceSize)
                return blobPath;
        }

        Directory.CreateDirectory(Path.GetDirectoryName(blobPath)!);
        var tempPath = blobPath + $".{Guid.NewGuid():N}.tmp";
        File.Copy(sourceFilePath, tempPath, true);
        File.Move(tempPath, blobPath, true);
        return blobPath;
    }

    public static string ComputeFileSha256(string filePath)
    {
        using var stream = File.OpenRead(filePath);
        var hash = SHA256.HashData(stream);
        return Convert.ToHexString(hash).ToLowerInvariant();
    }

    public static string SanitizeName(string value)
    {
        if (string.IsNullOrWhiteSpace(value))
            return "unknown";
        return string.Concat(value.Select(ch => char.IsLetterOrDigit(ch) || ch is '.' or '-' or '_' ? ch : '_'));
    }

    public static string ManifestPath(string backupDirectory) => Path.Combine(backupDirectory, "manifest.json");
}
