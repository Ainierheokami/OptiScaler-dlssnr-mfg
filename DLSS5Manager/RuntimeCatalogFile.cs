using System.Reflection;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DLSS5Manager;

/// <summary>
/// 运行库清单文件。内置一份，也可从本仓库的 main 分支取得更新的一份；Revision 大的优先。
/// 收录新版本时更新 RuntimeCatalog.json 并增大 revision，同组最新的版本放在最前面。
/// </summary>
public sealed partial record RuntimeCatalogFile(int Schema, long Revision, List<RuntimeItem> Items)
{
    private const int SupportedSchema = 1;
    private const int MaxBytes = 1024 * 1024;
    private const string ResourceName = "RuntimeCatalog.json";
    private const string DefaultRepository = "https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg";

    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web);

    public static RuntimeCatalogFile LoadEmbedded()
    {
        using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(ResourceName)
            ?? throw new InvalidOperationException("程序内缺少运行库清单。");
        using var buffer = new MemoryStream();
        stream.CopyTo(buffer);
        return Parse(buffer.ToArray());
    }

    /// <summary>读取上次联网取得的清单；没有、损坏或不如内置的新时返回内置清单。</summary>
    public static RuntimeCatalogFile LoadNewest(AppStore store)
    {
        var embedded = LoadEmbedded();
        try
        {
            var path = CachePath(store);
            if (File.Exists(path) && Parse(File.ReadAllBytes(path)) is { } cached && cached.Revision > embedded.Revision)
                return cached.OnlyKnownGroups(embedded);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            // 使用内置清单
        }
        return embedded;
    }

    /// <summary>
    /// 从 GitHub 接口取得清单。清单里的 SHA-256 是下载校验的依据，因此不走下载加速镜像。
    /// </summary>
    public static async Task<(RuntimeCatalogFile File, byte[] Content)> FetchAsync(string releasesApiUrl)
    {
        var match = RepositoryUrl().Match(releasesApiUrl);
        var repository = match.Success ? match.Groups[1].Value : DefaultRepository;
        var content = await PackageService.GetApiBytesAsync(
            new Uri($"{repository}/contents/DLSS5Manager/{ResourceName}?ref=main"),
            "application/vnd.github.raw+json",
            MaxBytes);
        return (Parse(content).OnlyKnownGroups(LoadEmbedded()), content);
    }

    public static void Save(AppStore store, byte[] content)
    {
        var path = CachePath(store);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllBytes(path + ".tmp", content);
        File.Move(path + ".tmp", path, true);
    }

    /// <summary>上游已发布、清单还没收录的版本，例如“FidelityFX-SDK v2.4.0”。查询失败的仓库直接跳过。</summary>
    public static async Task<IReadOnlyList<string>> FindUnlistedAsync(IReadOnlyList<RuntimeItem> catalog)
    {
        var repositories = catalog
            .SelectMany(item => item.Sources.Select(source => (item.Version, Path: new Uri(source.Url).AbsolutePath.Split('/'))))
            .GroupBy(x => $"{x.Path[1]}/{x.Path[2]}", x => x.Version);
        var results = await Task.WhenAll(repositories.Select(async repository =>
        {
            try
            {
                var content = await PackageService.GetApiBytesAsync(
                    new Uri($"https://api.github.com/repos/{repository.Key}/releases/latest"),
                    "application/vnd.github+json",
                    MaxBytes);
                using var document = JsonDocument.Parse(content);
                var tag = document.RootElement.GetProperty("tag_name").GetString() ?? string.Empty;
                return tag.Length == 0 || repository.Contains(tag.TrimStart('v'))
                    ? null
                    : $"{repository.Key.Split('/')[1]} {tag}";
            }
            catch (Exception ex) when (NetworkService.IsNetworkError(ex) ||
                ex is JsonException or KeyNotFoundException or InvalidDataException)
            {
                return null;
            }
        }));
        return results.OfType<string>().ToArray();
    }

    private static RuntimeCatalogFile Parse(byte[] content)
    {
        RuntimeCatalogFile? file;
        try
        {
            var text = content.AsSpan();
            if (text.StartsWith("\uFEFF"u8))
                text = text[3..];
            // 1.2.2 及更早的清单是没有版本号的数组
            file = text.TrimStart(" \r\n\t"u8).StartsWith("["u8)
                ? new RuntimeCatalogFile(SupportedSchema, 0, JsonSerializer.Deserialize<List<RuntimeItem>>(text, JsonOptions) ?? [])
                : JsonSerializer.Deserialize<RuntimeCatalogFile>(text, JsonOptions);
        }
        catch (JsonException ex)
        {
            throw new InvalidDataException("运行库清单无法识别。", ex);
        }

        if (file is { Schema: > SupportedSchema })
            throw new InvalidDataException("新的运行库清单需要更新版本的管理器，请先升级管理器。");
        if (file?.Items is not { Count: > 0 })
            throw new InvalidDataException("运行库清单是空的。");
        try
        {
            RuntimeService.ValidateCatalog(file.Items);
        }
        catch (Exception ex) when (ex is InvalidOperationException or NullReferenceException or ArgumentNullException)
        {
            throw new InvalidDataException($"运行库清单无效：{ex.Message}", ex);
        }
        return file;
    }

    // 新的组需要配套的部署规则，旧版管理器不认识时忽略
    private RuntimeCatalogFile OnlyKnownGroups(RuntimeCatalogFile embedded)
    {
        var groups = embedded.Items.Select(x => x.Group).ToHashSet();
        return this with { Items = Items.Where(x => groups.Contains(x.Group)).ToList() };
    }

    private static string CachePath(AppStore store) => Path.Combine(store.DataDirectory, "runtime-catalog.json");

    [GeneratedRegex("^(.+/repos/[^/]+/[^/]+)/releases")]
    private static partial Regex RepositoryUrl();
}
