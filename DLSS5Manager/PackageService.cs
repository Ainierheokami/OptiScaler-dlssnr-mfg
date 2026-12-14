using System.Diagnostics;
using System.IO.Compression;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace DLSS5Manager;

public static class PackageService
{
    public static readonly HttpClient Http = CreateHttpClient();

    public static Task<PackageInfo> LoadFromPathAsync(string path)
    {
        return Task.Run(() =>
        {
            if (string.IsNullOrWhiteSpace(path))
                throw new ArgumentException("没有选择 OptiScaler 包。", nameof(path));

            if (File.Exists(path) && string.Equals(Path.GetExtension(path), ".zip", StringComparison.OrdinalIgnoreCase))
            {
                var extracted = ExtractZipToCache(path);
                return LoadFromDirectory(extracted, path);
            }

            if (!Directory.Exists(path))
                throw new DirectoryNotFoundException($"找不到包路径：{path}");

            return LoadFromDirectory(path, path);
        });
    }

    public static async Task<PackageInfo> DownloadLatestAsync(
        string apiUrl,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        var release = await CheckLatestReleaseAsync(apiUrl, cancellationToken);
        if (string.IsNullOrWhiteSpace(release.CoreDownloadUrl))
            throw new InvalidOperationException("最新 Release 中没有找到 OptiScaler Core ZIP 包。文件名应包含 OptiScaler-core。");

        var zipPath = await DownloadAssetToDownloadsAsync(
            release.CoreAssetName ?? "OptiScaler-latest.zip",
            release.CoreDownloadUrl,
            progress,
            cancellationToken);

        progress?.Report("下载完成，正在检查包内容...");
        return await LoadFromPathAsync(zipPath);
    }

    public static async Task<ReleaseUpdateInfo> CheckLatestReleaseAsync(
        string apiUrl,
        CancellationToken cancellationToken = default)
    {
        if (!Uri.TryCreate(apiUrl, UriKind.Absolute, out var apiUri))
            throw new InvalidOperationException("更新源地址无效。请检查 GitHub API 地址。");

        using var response = await Http.GetAsync(apiUri, cancellationToken);
        response.EnsureSuccessStatusCode();
        await using var responseStream = await response.Content.ReadAsStreamAsync(cancellationToken);
        using var document = await JsonDocument.ParseAsync(responseStream, cancellationToken: cancellationToken);
        var root = document.RootElement;

        var tagName = root.TryGetProperty("tag_name", out var tagEl) ? tagEl.GetString() ?? string.Empty : string.Empty;
        var releaseName = root.TryGetProperty("name", out var nameEl) ? nameEl.GetString() ?? tagName : tagName;
        var body = root.TryGetProperty("body", out var bodyEl) ? bodyEl.GetString() : null;
        var htmlUrl = root.TryGetProperty("html_url", out var htmlEl) ? htmlEl.GetString() : null;
        DateTimeOffset? publishedAt = root.TryGetProperty("published_at", out var pubEl) &&
            DateTimeOffset.TryParse(pubEl.GetString(), out var parsedDate)
            ? parsedDate
            : null;

        string? coreAssetName = null;
        string? coreUrl = null;
        long coreSize = 0;
        string? fallbackCoreName = null;
        string? fallbackCoreUrl = null;
        long fallbackCoreSize = 0;

        string? managerAssetName = null;
        string? managerUrl = null;
        long managerSize = 0;

        if (root.TryGetProperty("assets", out var assets) && assets.ValueKind == JsonValueKind.Array)
        {
            foreach (var asset in assets.EnumerateArray())
            {
                if (!asset.TryGetProperty("name", out var assetNameEl) ||
                    !asset.TryGetProperty("browser_download_url", out var urlEl))
                    continue;

                var name = assetNameEl.GetString() ?? string.Empty;
                var url = urlEl.GetString();
                var size = asset.TryGetProperty("size", out var sizeEl) && sizeEl.TryGetInt64(out var s) ? s : 0;
                if (!name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase) || string.IsNullOrWhiteSpace(url))
                    continue;

                if (name.StartsWith("OptiScaler-core-", StringComparison.OrdinalIgnoreCase))
                {
                    coreAssetName = name;
                    coreUrl = url;
                    coreSize = size;
                }
                else if (name.StartsWith("DLSS5Manager-", StringComparison.OrdinalIgnoreCase))
                {
                    managerAssetName = name;
                    managerUrl = url;
                    managerSize = size;
                }
                else if (fallbackCoreUrl is null &&
                         name.Contains("OptiScaler", StringComparison.OrdinalIgnoreCase) &&
                         !name.Contains("steam", StringComparison.OrdinalIgnoreCase) &&
                         !name.Contains("manager", StringComparison.OrdinalIgnoreCase))
                {
                    fallbackCoreName = name;
                    fallbackCoreUrl = url;
                    fallbackCoreSize = size;
                }
            }
        }

        if (coreUrl is null && fallbackCoreUrl is not null)
        {
            coreAssetName = fallbackCoreName;
            coreUrl = fallbackCoreUrl;
            coreSize = fallbackCoreSize;
        }

        var remoteCoreVersion = ExtractCoreVersion(coreAssetName, tagName);
        var remoteManagerVersion = ExtractManagerVersion(managerAssetName, body);
        var hasManagerUpdate = CompareSemVer(remoteManagerVersion, ManagerVersionInfo.Current) > 0;

        return new ReleaseUpdateInfo
        {
            TagName = tagName,
            ReleaseName = releaseName,
            ReleaseNotes = body,
            PublishedAt = publishedAt,
            HtmlUrl = htmlUrl,
            CoreAssetName = coreAssetName,
            CoreDownloadUrl = coreUrl,
            CoreAssetSize = coreSize,
            RemoteCoreVersion = remoteCoreVersion,
            ManagerAssetName = managerAssetName,
            ManagerDownloadUrl = managerUrl,
            ManagerAssetSize = managerSize,
            RemoteManagerVersion = remoteManagerVersion,
            HasManagerUpdate = hasManagerUpdate
        };
    }

    public static async Task<string> DownloadAssetToDownloadsAsync(
        string fileName,
        string downloadUrl,
        IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        var downloadDirectory = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "DLSS5Manager", "downloads");
        Directory.CreateDirectory(downloadDirectory);
        var zipPath = Path.Combine(downloadDirectory, SanitizeFileName(fileName));

        progress?.Report($"正在下载 {fileName}...");
        using (var downloadResponse = await Http.GetAsync(downloadUrl, HttpCompletionOption.ResponseHeadersRead, cancellationToken))
        {
            downloadResponse.EnsureSuccessStatusCode();
            var totalBytes = downloadResponse.Content.Headers.ContentLength ?? 0;
            await using var input = await downloadResponse.Content.ReadAsStreamAsync(cancellationToken);
            await using var output = File.Create(zipPath);

            var buffer = new byte[81920];
            long receivedBytes = 0;
            var lastStep = -1;
            int count;
            while ((count = await input.ReadAsync(buffer, cancellationToken)) > 0)
            {
                await output.WriteAsync(buffer.AsMemory(0, count), cancellationToken);
                receivedBytes += count;
                if (totalBytes <= 0)
                    continue;

                var step = (int)(receivedBytes * 10 / totalBytes);
                if (step == lastStep)
                    continue;
                lastStep = step;
                progress?.Report(
                    $"下载进度 {step * 10}%（{receivedBytes / 1048576.0:F1} / {totalBytes / 1048576.0:F1} MB）");
            }
        }

        return zipPath;
    }

    public static PackageInfo LoadFromDirectory(string directory, string source)
    {
        var packageRoot = FindPackageRoot(directory);
        var root = packageRoot.RootDirectory;
        var optiScalerPath = Path.Combine(root, "OptiScaler.dll");
        var forwarderPath = Path.Combine(root, "nvngx.dll_dlssnr.dll");
        if (!File.Exists(forwarderPath))
            throw new InvalidOperationException("所选 OptiScaler 包缺少必需文件 nvngx.dll_dlssnr.dll。");

        var versionInfo = FileVersionInfo.GetVersionInfo(optiScalerPath);
        var version = versionInfo.ProductVersion?.Trim();
        if (string.IsNullOrWhiteSpace(version))
            version = new DirectoryInfo(root).Name;

        var optiScalerSha256 = AppStore.ComputeFileSha256(optiScalerPath);
        var warnings = packageRoot.Warnings.ToList();
        var runtime = packageRoot.Runtime;
        if (runtime.IncludesOptiScalerIni && !File.Exists(Path.Combine(root, "OptiScaler.ini")))
            warnings.Add("包清单声明包含 OptiScaler.ini，但文件实际缺失。");
        if (runtime.IncludesD3D12Core && !File.Exists(Path.Combine(root, "OptiScaler", "D3D12_OptiScaler", "D3D12Core.dll")))
            warnings.Add("包清单声明包含 D3D12Core.dll，但文件实际缺失。");
        if (!runtime.IncludesD3D12Core)
            warnings.Add("包清单未声明 D3D12Core.dll，Agility SDK 运行时将由外部安装包提供。");
        if (!runtime.IncludesFfx)
            warnings.Add("包清单未声明 FFX 运行时，FSR 相关功能可能需要单独的伴侣运行时。");
        if (!runtime.IncludesXeSS)
            warnings.Add("包清单未声明 XeSS/XeFG 运行时，XeSS 相关功能可能需要单独的伴侣运行时。");
        if (!runtime.IncludesStreamline)
            warnings.Add("包清单未声明 Streamline 运行时，DLSS/Reflex 相关功能可能需要单独的伴侣运行时。");

        return new PackageInfo
        {
            Id = $"{AppStore.SanitizeName(version)}_{optiScalerSha256[..8]}",
            RootDirectory = root,
            OptiScalerPath = optiScalerPath,
            Version = version,
            OptiScalerSha256 = optiScalerSha256,
            Source = source,
            HasManifest = packageRoot.HasManifest,
            IncludesOptiScalerIni = runtime.IncludesOptiScalerIni,
            IncludesD3D12Core = runtime.IncludesD3D12Core,
            IncludesFfx = runtime.IncludesFfx,
            IncludesXeSS = runtime.IncludesXeSS,
            IncludesStreamline = runtime.IncludesStreamline,
            Warnings = warnings
        };
    }

    public static IReadOnlyList<string> ValidateIniFile(string path)
    {
        var warnings = new List<string>();
        if (!File.Exists(path))
            return warnings;

        byte[] bytes;
        try
        {
            bytes = File.ReadAllBytes(path);
        }
        catch (Exception ex)
        {
            warnings.Add($"无法读取 OptiScaler.ini：{ex.Message}");
            return warnings;
        }

        if (bytes.AsSpan().StartsWith(new byte[] { 0xFF, 0xFE }) ||
            bytes.AsSpan().StartsWith(new byte[] { 0xFE, 0xFF }))
        {
            warnings.Add("OptiScaler.ini 使用 UTF-16 编码，安装器仅将其作为异常编码保留。");
            return warnings;
        }

        string text;
        try
        {
            text = new UTF8Encoding(false, true).GetString(bytes);
        }
        catch (DecoderFallbackException)
        {
            warnings.Add("OptiScaler.ini 不是有效的 UTF-8 文本。");
            return warnings;
        }

        if (text.Contains('\uFFFD'))
            warnings.Add("OptiScaler.ini 包含损坏字符替换符。");

        var sections = text.Split('\n')
            .Select(line => line.Trim().TrimEnd('\r'))
            .Where(line => line.StartsWith('[') && line.EndsWith(']'))
            .ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var section in new[] { "[Libraries]", "[Log]", "[FrameGen]" })
        {
            if (!sections.Contains(section))
                warnings.Add($"OptiScaler.ini 缺少基础节 {section}。");
        }

        return warnings;
    }

    private static string? ExtractCoreVersion(string? assetName, string? tagName)
    {
        if (!string.IsNullOrWhiteSpace(assetName))
        {
            var stem = Path.GetFileNameWithoutExtension(assetName);
            const string prefix = "OptiScaler-core-";
            if (stem.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
                return stem[prefix.Length..];
        }

        return string.IsNullOrWhiteSpace(tagName) ? null : tagName.TrimStart('v', 'V');
    }

    private static string? ExtractManagerVersion(string? assetName, string? releaseBody)
    {
        if (!string.IsNullOrWhiteSpace(releaseBody))
        {
            var match = System.Text.RegularExpressions.Regex.Match(
                releaseBody,
                @"(?:DLSS5Manager|ManagerVersion)\s*[:=]?\s*v?(\d+\.\d+\.\d+)",
                System.Text.RegularExpressions.RegexOptions.IgnoreCase);
            if (match.Success)
                return match.Groups[1].Value;
        }

        if (!string.IsNullOrWhiteSpace(assetName))
        {
            var match = System.Text.RegularExpressions.Regex.Match(
                assetName,
                @"DLSS5Manager-v?(\d+\.\d+\.\d+)",
                System.Text.RegularExpressions.RegexOptions.IgnoreCase);
            if (match.Success)
                return match.Groups[1].Value;
        }

        return null;
    }

    public static int CompareSemVer(string? left, string? right)
    {
        if (!TryParseSemVer(left, out var lv) || !TryParseSemVer(right, out var rv))
            return 0;
        return lv.CompareTo(rv);
    }

    private static bool TryParseSemVer(string? text, out Version version)
    {
        version = new Version(0, 0, 0);
        if (string.IsNullOrWhiteSpace(text))
            return false;

        var clean = text.Trim().TrimStart('v', 'V');
        var dash = clean.IndexOf('-');
        if (dash > 0)
            clean = clean[..dash];
        return Version.TryParse(clean, out version!);
    }

    private static PackageRootInfo FindPackageRoot(string directory)
    {
        var fullDirectory = Path.GetFullPath(directory);
        var candidates = new List<string>();
        var direct = Path.Combine(fullDirectory, "OptiScaler.dll");
        if (File.Exists(direct))
            candidates.Add(fullDirectory);

        candidates.AddRange(Directory.EnumerateFiles(fullDirectory, "OptiScaler.dll", SearchOption.AllDirectories)
            .Select(Path.GetDirectoryName)
            .Where(path => path is not null)
            .Select(path => path!));
        candidates = candidates.Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        if (candidates.Count == 0)
            throw new InvalidOperationException("所选目录中没有找到 OptiScaler.dll。");

        foreach (var candidate in candidates.OrderBy(path => path.Length))
        {
            var manifestPath = Path.Combine(candidate, "package.json");
            if (!File.Exists(manifestPath))
                continue;

            var runtime = ReadManifest(manifestPath);
            return new PackageRootInfo(candidate, true, runtime, []);
        }

        var oldRoot = candidates[0];
        return new PackageRootInfo(
            oldRoot,
            false,
            InferRuntime(oldRoot),
            ["包目录没有 package.json，按旧版目录兼容模式加载，运行时清单未验证。"]);
    }

    private static RuntimeCapabilities ReadManifest(string manifestPath)
    {
        using var document = JsonDocument.Parse(File.ReadAllText(manifestPath));
        var root = document.RootElement;
        if (!root.TryGetProperty("packageType", out var type) ||
            !string.Equals(type.GetString(), "core", StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException($"包清单无效：{manifestPath} 的 packageType 必须为 core。");
        }

        if (!root.TryGetProperty("runtimeCapabilities", out var runtime))
            return InferRuntime(Path.GetDirectoryName(manifestPath)!);

        return new RuntimeCapabilities(
            ReadBool(runtime, "includesOptiScalerIni"),
            ReadBool(runtime, "includesD3D12Core"),
            ReadBool(runtime, "includesFfx"),
            ReadBool(runtime, "includesXeSS"),
            ReadBool(runtime, "includesStreamline"));
    }

    private static RuntimeCapabilities InferRuntime(string root)
    {
        return new RuntimeCapabilities(
            File.Exists(Path.Combine(root, "OptiScaler.ini")),
            File.Exists(Path.Combine(root, "OptiScaler", "D3D12_OptiScaler", "D3D12Core.dll")),
            Directory.EnumerateFiles(root, "amd_fidelityfx*.dll", SearchOption.AllDirectories).Any(),
            Directory.EnumerateFiles(root, "libxess*.dll", SearchOption.AllDirectories).Any(),
            Directory.EnumerateFiles(root, "sl.*.dll", SearchOption.AllDirectories).Any());
    }

    private static bool ReadBool(JsonElement parent, string name)
    {
        return parent.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.True;
    }

    private sealed record PackageRootInfo(
        string RootDirectory,
        bool HasManifest,
        RuntimeCapabilities Runtime,
        IReadOnlyList<string> Warnings);

    private sealed record RuntimeCapabilities(
        bool IncludesOptiScalerIni,
        bool IncludesD3D12Core,
        bool IncludesFfx,
        bool IncludesXeSS,
        bool IncludesStreamline);

    private static string ExtractZipToCache(string zipPath)
    {
        var fullPath = Path.GetFullPath(zipPath);
        var stamp = File.GetLastWriteTimeUtc(fullPath).Ticks.ToString();
        using var sha = SHA256.Create();
        var keyBytes = sha.ComputeHash(Encoding.UTF8.GetBytes(fullPath + stamp));
        var key = Convert.ToHexString(keyBytes)[..16].ToLowerInvariant();
        var root = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "DLSS5Manager", "packages", key);
        var marker = Path.Combine(root, ".extracted");
        if (!File.Exists(marker))
        {
            if (Directory.Exists(root))
                Directory.Delete(root, true);
            Directory.CreateDirectory(root);
            ZipFile.ExtractToDirectory(zipPath, root, true);
            File.WriteAllText(marker, fullPath);
        }

        return root;
    }

    private static HttpClient CreateHttpClient()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromMinutes(10) };
        client.DefaultRequestHeaders.UserAgent.Add(new ProductInfoHeaderValue("DLSS5Manager", ManagerVersionInfo.Current));
        client.DefaultRequestHeaders.Accept.Add(new MediaTypeWithQualityHeaderValue("application/vnd.github+json"));
        return client;
    }

    private static string SanitizeFileName(string name)
    {
        foreach (var invalid in Path.GetInvalidFileNameChars())
            name = name.Replace(invalid, '_');
        return name;
    }
}
