using System.Diagnostics;
using System.IO.Compression;
using System.Net.Http.Headers;
using System.Security.Cryptography;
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
        var root = FindPackageRoot(directory);
        var optiScalerPath = Path.Combine(root, "OptiScaler.dll");
        var versionInfo = FileVersionInfo.GetVersionInfo(optiScalerPath);
        var version = versionInfo.ProductVersion?.Trim();
        if (string.IsNullOrWhiteSpace(version))
            version = new DirectoryInfo(root).Name;

        return new PackageInfo
        {
            RootDirectory = root,
            OptiScalerPath = optiScalerPath,
            Version = version,
            Source = source
        };
    }

    private static string FindPackageRoot(string directory)
    {
        var direct = Path.Combine(directory, "OptiScaler.dll");
        if (File.Exists(direct))
            return directory;

        var candidate = Directory.EnumerateFiles(directory, "OptiScaler.dll", SearchOption.AllDirectories)
            .FirstOrDefault();
        if (candidate is null)
            throw new InvalidOperationException("所选目录中没有找到 OptiScaler.dll。");

        return Path.GetDirectoryName(candidate)
            ?? throw new InvalidOperationException("无法确定 OptiScaler 包目录。");
    }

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
