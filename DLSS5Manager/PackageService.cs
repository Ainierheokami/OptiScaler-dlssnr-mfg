using System.Diagnostics;
using System.IO.Compression;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace DLSS5Manager;

public static class PackageService
{
    private static readonly HttpClient Http = CreateHttpClient();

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
        if (!Uri.TryCreate(apiUrl, UriKind.Absolute, out var apiUri))
            throw new InvalidOperationException("更新源地址无效。请检查 GitHub API 地址。");

        progress?.Report("正在查询最新 Release...");
        using var response = await Http.GetAsync(apiUri, cancellationToken);
        response.EnsureSuccessStatusCode();
        await using var responseStream = await response.Content.ReadAsStreamAsync(cancellationToken);
        using var document = await JsonDocument.ParseAsync(responseStream, cancellationToken: cancellationToken);

        if (!document.RootElement.TryGetProperty("assets", out var assets))
            throw new InvalidOperationException("该 Release 没有可下载的资源。");

        JsonElement selected = default;
        JsonElement fallback = default;
        foreach (var asset in assets.EnumerateArray())
        {
            if (!asset.TryGetProperty("name", out var nameElement) ||
                !asset.TryGetProperty("browser_download_url", out var urlElement))
                continue;

            var name = nameElement.GetString() ?? string.Empty;
            if (!name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
                continue;

            // Core is the manager's update payload. A release may also contain a
            // separately supplied Steam/runtime archive, which must never be selected
            // because it does not contain the project DLLs.
            if (name.StartsWith("OptiScaler-core-", StringComparison.OrdinalIgnoreCase))
            {
                selected = asset;
                break;
            }

            if (fallback.ValueKind == JsonValueKind.Undefined &&
                name.Contains("OptiScaler", StringComparison.OrdinalIgnoreCase) &&
                !name.Contains("steam", StringComparison.OrdinalIgnoreCase) &&
                !name.Contains("manager", StringComparison.OrdinalIgnoreCase))
            {
                fallback = asset;
            }
        }

        if (selected.ValueKind == JsonValueKind.Undefined)
            selected = fallback;

        if (selected.ValueKind == JsonValueKind.Undefined)
            throw new InvalidOperationException("最新 Release 中没有找到 OptiScaler Core ZIP 包。文件名应包含 OptiScaler-core。");

        var assetName = selected.GetProperty("name").GetString() ?? "OptiScaler-latest.zip";
        var downloadUrl = selected.GetProperty("browser_download_url").GetString()
            ?? throw new InvalidOperationException("Release 资源缺少下载地址。");
        var downloadDirectory = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "DLSS5Manager", "downloads");
        Directory.CreateDirectory(downloadDirectory);
        var zipPath = Path.Combine(downloadDirectory, SanitizeFileName(assetName));

        progress?.Report($"正在下载 {assetName}...");
        using (var downloadResponse = await Http.GetAsync(downloadUrl, HttpCompletionOption.ResponseHeadersRead, cancellationToken))
        {
            downloadResponse.EnsureSuccessStatusCode();
            var totalBytes = downloadResponse.Content.Headers.ContentLength ?? 0;
            await using var input = await downloadResponse.Content.ReadAsStreamAsync(cancellationToken);

            // The file must be closed before the ZIP is opened for extraction below: File.Create
            // holds it exclusively, so loading the package inside this scope fails with a sharing
            // violation and can read a partially flushed archive.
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

                // One line per 10 % keeps the activity log readable.
                var step = (int)(receivedBytes * 10 / totalBytes);
                if (step == lastStep)
                    continue;
                lastStep = step;
                progress?.Report(
                    $"下载进度 {step * 10}%（{receivedBytes / 1048576.0:F1} / {totalBytes / 1048576.0:F1} MB）");
            }
        }

        progress?.Report("下载完成，正在检查包内容...");
        return await LoadFromPathAsync(zipPath);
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
            RootDirectory = root,
            OptiScalerPath = optiScalerPath,
            Version = version,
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
        var keyBytes = sha.ComputeHash(System.Text.Encoding.UTF8.GetBytes(fullPath + stamp));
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
        client.DefaultRequestHeaders.UserAgent.Add(new ProductInfoHeaderValue("DLSS5Manager", "1.0"));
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
