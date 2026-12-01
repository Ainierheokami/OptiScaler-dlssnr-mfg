using System.Text.Json;
using System.Text.Json.Serialization;

namespace DLSS5Manager;

public sealed class ManagerSettings
{
    public List<GameProfile> Games { get; set; } = [];
    public string? LastPackagePath { get; set; }
    public string GitHubApiUrl { get; set; } = "https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases/latest";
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

    [JsonIgnore]
    public string DisplayPath => string.IsNullOrWhiteSpace(GameExePath) ? InstallDirectory : GameExePath;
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
    public required string RootDirectory { get; init; }
    public required string OptiScalerPath { get; init; }
    public required string Version { get; init; }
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

public sealed class BackupManifest
{
    public string GameDirectory { get; set; } = string.Empty;
    public string PackageVersion { get; set; } = string.Empty;
    public string ProxyName { get; set; } = string.Empty;
    public DateTimeOffset CreatedAt { get; set; }
    public bool RollbackRequired { get; set; }
    public List<BackupEntry> Entries { get; set; } = [];
}

public sealed class BackupEntry
{
    public string RelativePath { get; set; } = string.Empty;
    public bool ExistedBefore { get; set; }
    public string? BackupFile { get; set; }
}

public sealed class InstallationResult
{
    public required string InstalledVersion { get; init; }
    public required string InstalledProxyName { get; init; }
    public required string BackupPath { get; init; }
    public int FilesCopied { get; init; }
}

public sealed class AppStore
{
    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true,
        PropertyNameCaseInsensitive = true
    };

    public string DataDirectory { get; } = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "DLSS5Manager");

    public string SettingsPath => Path.Combine(DataDirectory, "settings.json");

    public ManagerSettings Load()
    {
        if (!File.Exists(SettingsPath))
            return new ManagerSettings();

        try
        {
            var json = File.ReadAllText(SettingsPath);
            var result = JsonSerializer.Deserialize<ManagerSettings>(json, JsonOptions) ?? new ManagerSettings();
            result.Games ??= [];
            result.GitHubApiUrl = string.IsNullOrWhiteSpace(result.GitHubApiUrl)
                ? "https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases/latest"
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

    public string CreateBackupDirectory(string profileId, string version)
    {
        var safeVersion = string.Concat(version.Select(ch => char.IsLetterOrDigit(ch) || ch is '.' or '-' or '_' ? ch : '_'));
        var directory = Path.Combine(DataDirectory, "backups", profileId, $"{DateTime.Now:yyyyMMdd-HHmmss}-{safeVersion}");
        Directory.CreateDirectory(directory);
        return directory;
    }

    public static string ManifestPath(string backupDirectory) => Path.Combine(backupDirectory, "manifest.json");
}
