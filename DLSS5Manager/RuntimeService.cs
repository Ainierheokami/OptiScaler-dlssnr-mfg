using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO.Compression;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DLSS5Manager;

/// <summary>清单中的单个文件。Entry 为空表示下载内容本身就是该文件，否则为 ZIP 内的精确条目名。</summary>
public sealed record RuntimeFile(string Entry, IReadOnlyList<string> Targets, string Sha256);

public sealed record RuntimeSource(string Url, long Bytes, string Sha256, IReadOnlyList<RuntimeFile> Files)
{
    public string FileName => Path.GetFileName(new Uri(Url).AbsolutePath);
}

public sealed record RuntimeItem(string Group, string Name, string Version, IReadOnlyList<RuntimeSource> Sources)
{
    public bool IsStandalone => Group == RuntimeService.StandaloneGroup;
    public long DownloadBytes => Sources.Sum(x => x.Bytes);
    public IEnumerable<RuntimeFile> Files => Sources.SelectMany(x => x.Files);
}

public enum RuntimeCacheState
{
    Missing,
    Ready,
    Broken
}

/// <summary>State: none / installed / mixed / unknown。</summary>
public sealed record RuntimeInstallState(string State, string? Version);

public sealed record RuntimeProgress(string Group, string Version, string Stage, int Percent);

/// <summary>一次部署的完整预览。BlockReason 非空时不得执行。</summary>
public sealed class RuntimeDeployPlan
{
    public required RuntimeItem Item { get; init; }
    public Dictionary<string, string> Files { get; } = new(StringComparer.OrdinalIgnoreCase);
    public Dictionary<string, string> ExpectedHashes { get; } = new(StringComparer.OrdinalIgnoreCase);
    public List<string> Remove { get; } = [];
    public List<string> Keep { get; } = [];
    public List<string> Warnings { get; } = [];
    public string? BlockReason { get; set; }
}

public sealed partial class RuntimeService
{
    public const string StandaloneGroup = "standalone";
    public const string SidecarGroup = "sidecar";
    public const string MfgUnlockerGroup = "mfgunlocker";
    private const string ResourceName = "RuntimeCatalog.json";
    private const string IndexName = "verified.json";
    private const string StandaloneIni = "dlssg_sm86.ini";
    private const string SidecarIni = "OptiScaler/dlssg_sm86/dlssg_sm86.ini";
    private const string SidecarManifest = "OptiScaler/dlssg_sm86/dlssg_sm86.manifest";
    private const string SidecarBackend = "OptiScaler/dlssg_sm86/dlssg_sm86/backend/sm86_backend.dll";
    private const string SidecarLoader = "OptiScaler/dlssg_sm86/dlssg_sm86.dll";
    private const string StandaloneProxy = "version.dll";
    private const string StandaloneBackend = "dlssg_sm86/backend/sm86_backend.dll";
    private const long MaxFileBytes = 512L * 1024 * 1024;
    private const int MaxRedirects = 5;

    // 下载与每一跳重定向都只允许落在这些主机上
    private static readonly HashSet<string> TrustedHosts = new(StringComparer.OrdinalIgnoreCase)
    {
        "github.com",
        "raw.githubusercontent.com",
        "objects.githubusercontent.com",
        "release-assets.githubusercontent.com"
    };

    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web);

    private readonly AppStore _store;
    private readonly HttpClient _http;
    private readonly TimeSpan _stallTimeout;
    private readonly ConcurrentDictionary<string, (long Length, DateTime WriteTimeUtc, string Sha256)> _hashCache =
        new(StringComparer.OrdinalIgnoreCase);

    public RuntimeService(
        AppStore store,
        IReadOnlyList<RuntimeItem>? catalog = null,
        HttpMessageHandler? handler = null,
        TimeSpan? stallTimeout = null)
    {
        _store = store;
        Catalog = catalog ?? LoadEmbeddedCatalog();
        ValidateCatalog(Catalog);
        _stallTimeout = stallTimeout ?? TimeSpan.FromSeconds(60);
        // 重定向由 OpenTrustedAsync 逐跳校验，不能交给处理器自动跟随
        _http = new HttpClient(handler ?? new SocketsHttpHandler
        {
            AllowAutoRedirect = false,
            ConnectTimeout = TimeSpan.FromSeconds(20)
        })
        {
            Timeout = Timeout.InfiniteTimeSpan
        };
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("DLSS5Manager");
    }

    public IReadOnlyList<RuntimeItem> Catalog { get; }

    public string RootDirectory => Path.Combine(_store.DataDirectory, "runtimes");

    public RuntimeItem Find(string? group, string? version)
    {
        return Catalog.FirstOrDefault(x => x.Group == group && x.Version == version)
            ?? throw new InvalidOperationException("运行库清单中没有这个版本。");
    }

    // ---------------------------------------------------------------- 清单

    public static IReadOnlyList<RuntimeItem> LoadEmbeddedCatalog()
    {
        using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(ResourceName)
            ?? throw new InvalidOperationException("程序内缺少运行库清单。");
        return JsonSerializer.Deserialize<List<RuntimeItem>>(stream, JsonOptions)
            ?? throw new InvalidOperationException("运行库清单无效。");
    }

    private static void ValidateCatalog(IReadOnlyList<RuntimeItem> catalog)
    {
        var ids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var item in catalog)
        {
            if (!SafeName().IsMatch(item.Group) || !SafeName().IsMatch(item.Version) || item.Version.Contains("..") ||
                !ids.Add($"{item.Group}/{item.Version}"))
                throw new InvalidOperationException($"运行库清单的组或版本无效：{item.Group}/{item.Version}");

            var targets = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var source in item.Sources)
            {
                if (!Uri.TryCreate(source.Url, UriKind.Absolute, out var uri) || !IsTrusted(uri))
                    throw new InvalidOperationException($"运行库清单包含不受信任的地址：{source.Url}");
                if (source.Bytes is <= 0 or > MaxFileBytes || !Sha256Text().IsMatch(source.Sha256))
                    throw new InvalidOperationException($"运行库清单的大小或哈希无效：{source.Url}");

                foreach (var file in source.Files)
                {
                    if (!Sha256Text().IsMatch(file.Sha256) || file.Targets.Count == 0 ||
                        file.Targets.Any(x => !IsSafeRelativePath(x) || !targets.Add(x)))
                        throw new InvalidOperationException($"运行库清单的文件项无效：{item.Name} {file.Entry}");
                }
            }
        }
    }

    private static bool IsTrusted(Uri uri) =>
        uri.Scheme == Uri.UriSchemeHttps && uri.IsDefaultPort && string.IsNullOrEmpty(uri.UserInfo) &&
        TrustedHosts.Contains(uri.Host);

    private static bool IsSafeRelativePath(string path) =>
        !string.IsNullOrWhiteSpace(path) && !path.Contains('\\') && !path.Contains(':') &&
        path.Split('/').All(part => part.Length > 0 && part is not ("." or "..") && SafeName().IsMatch(part));

    // ---------------------------------------------------------------- 缓存

    private string ItemDirectory(RuntimeItem item) => Path.Combine(RootDirectory, item.Group, item.Version);

    // 缓存内以 SHA-256 命名，来源路径不会进入本地文件系统
    public string CachedPath(RuntimeItem item, RuntimeFile file) => Path.Combine(ItemDirectory(item), file.Sha256);

    /// <summary>快速状态：只比对文件是否齐全、大小是否与校验通过时一致。完整复验见 <see cref="VerifyAsync"/>。</summary>
    public RuntimeCacheState GetCacheState(RuntimeItem item)
    {
        var directory = ItemDirectory(item);
        if (!Directory.Exists(directory))
            return RuntimeCacheState.Missing;

        try
        {
            var index = JsonSerializer.Deserialize<Dictionary<string, long>>(
                File.ReadAllText(Path.Combine(directory, IndexName)), JsonOptions) ?? [];
            return item.Files.All(file =>
            {
                var info = new FileInfo(CachedPath(item, file));
                return info.Exists && index.TryGetValue(file.Sha256, out var length) && info.Length == length;
            })
                ? RuntimeCacheState.Ready
                : RuntimeCacheState.Broken;
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException)
        {
            return RuntimeCacheState.Broken;
        }
    }

    public async Task<bool> VerifyAsync(RuntimeItem item, CancellationToken cancellationToken = default)
    {
        var valid = true;
        foreach (var file in item.Files.DistinctBy(x => x.Sha256))
        {
            var path = CachedPath(item, file);
            valid &= File.Exists(path) && await HashFileAsync(path, cancellationToken) == file.Sha256;
        }

        // 索引只记录大小，内容被同尺寸改写时必须让快速状态也变为损坏
        if (!valid)
            File.Delete(Path.Combine(EnsureItemDirectoryIsPlain(item), IndexName));
        return valid;
    }

    public void DeleteCache(RuntimeItem item)
    {
        var directory = EnsureItemDirectoryIsPlain(item);
        if (Directory.Exists(directory))
            Directory.Delete(directory, true);
    }

    public Task DownloadAsync(
        RuntimeItem item,
        IProgress<RuntimeProgress>? progress = null,
        CancellationToken cancellationToken = default)
    {
        return PopulateAsync(item, async (source, staging, token) =>
        {
            var path = Path.Combine(staging, "download");
            await DownloadSourceAsync(item, source, path, progress, token);
            return path;
        }, progress, cancellationToken);
    }

    /// <summary>离线导入。按 SHA-256 匹配，与文件名无关；必须凑齐该版本的全部来源文件。</summary>
    public async Task ImportAsync(
        RuntimeItem item,
        IReadOnlyList<string> paths,
        IProgress<RuntimeProgress>? progress = null,
        CancellationToken cancellationToken = default)
    {
        var matched = new Dictionary<string, string>();
        foreach (var path in paths)
        {
            var length = new FileInfo(path).Length;
            if (item.Sources.All(x => x.Bytes != length))
                continue;
            matched[await HashFileAsync(path, cancellationToken)] = path;
        }

        var missing = item.Sources.Where(x => !matched.ContainsKey(x.Sha256)).Select(x => x.FileName).ToList();
        if (missing.Count > 0)
            throw new InvalidDataException(
                $"所选文件与 {item.Name} {item.Version} 的清单不符，缺少或校验不通过：{string.Join("、", missing)}");

        await PopulateAsync(item, (source, _, _) => Task.FromResult(matched[source.Sha256]), progress, cancellationToken);
    }

    private async Task PopulateAsync(
        RuntimeItem item,
        Func<RuntimeSource, string, CancellationToken, Task<string>> acquire,
        IProgress<RuntimeProgress>? progress,
        CancellationToken cancellationToken)
    {
        var final = EnsureItemDirectoryIsPlain(item);
        var staging = Path.Combine(RootDirectory, $".staging-{Guid.NewGuid():N}");
        var ready = Path.Combine(staging, "ready");
        Directory.CreateDirectory(ready);
        try
        {
            var index = new Dictionary<string, long>();
            foreach (var source in item.Sources)
            {
                var path = await acquire(source, staging, cancellationToken);
                progress?.Report(new RuntimeProgress(item.Group, item.Version, "正在校验", 100));

                // 校验与取出共用同一个不可写共享的句柄，避免校验后被替换
                await using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16, true);
                if (stream.Length != source.Bytes || await HashAsync(stream, cancellationToken) != source.Sha256)
                    throw new InvalidDataException($"{source.FileName} 的大小或 SHA-256 与清单不符，已丢弃。");

                await ExtractAsync(source, stream, ready, index, cancellationToken);
            }

            await File.WriteAllTextAsync(
                Path.Combine(ready, IndexName), JsonSerializer.Serialize(index, JsonOptions), cancellationToken);
            cancellationToken.ThrowIfCancellationRequested();

            Directory.CreateDirectory(Path.GetDirectoryName(final)!);
            var previous = Path.Combine(staging, "previous");
            var hadPrevious = Directory.Exists(final);
            if (hadPrevious)
                Directory.Move(final, previous);
            try
            {
                Directory.Move(ready, final);
            }
            catch
            {
                if (hadPrevious)
                    Directory.Move(previous, final);
                throw;
            }
        }
        finally
        {
            try
            {
                Directory.Delete(staging, true);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // 残留暂存目录由 CleanStaging 在下次启动时清理。
            }
        }
    }

    public void CleanStaging()
    {
        if (!Directory.Exists(RootDirectory))
            return;
        foreach (var directory in Directory.EnumerateDirectories(RootDirectory, ".staging-*"))
        {
            try
            {
                Directory.Delete(directory, true);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // 可能正被另一个管理器实例使用。
            }
        }
    }

    private static async Task ExtractAsync(
        RuntimeSource source,
        Stream stream,
        string directory,
        Dictionary<string, long> index,
        CancellationToken cancellationToken)
    {
        stream.Position = 0;
        using var archive = source.Files.Any(x => x.Entry.Length > 0)
            ? new ZipArchive(stream, ZipArchiveMode.Read, leaveOpen: true)
            : null;

        foreach (var file in source.Files)
        {
            var destination = Path.Combine(directory, file.Sha256);
            if (file.Entry.Length == 0)
            {
                stream.Position = 0;
                await WriteLimitedAsync(stream, destination, source.Bytes, cancellationToken);
            }
            else
            {
                var matches = archive!.Entries.Where(x => x.FullName == file.Entry).ToList();
                if (matches.Count != 1 || matches[0].Length > MaxFileBytes)
                    throw new InvalidDataException($"{source.FileName} 中的 {file.Entry} 缺失、重复或大小异常。");
                await using var input = matches[0].Open();
                await WriteLimitedAsync(input, destination, matches[0].Length, cancellationToken);
            }

            if (await HashFileAsync(destination, cancellationToken) != file.Sha256)
                throw new InvalidDataException($"{DisplayName(source, file)} 的 SHA-256 与清单不符。");
            if ((file.Targets[0].EndsWith(".dll", StringComparison.OrdinalIgnoreCase) ||
                file.Targets[0].EndsWith(".asi", StringComparison.OrdinalIgnoreCase)) && !IsX64Dll(destination))
                throw new InvalidDataException($"{DisplayName(source, file)} 不是有效的 x64 DLL。");
            index[file.Sha256] = new FileInfo(destination).Length;
        }
    }

    private static string DisplayName(RuntimeSource source, RuntimeFile file) =>
        file.Entry.Length == 0 ? source.FileName : file.Entry;

    private static async Task WriteLimitedAsync(Stream input, string path, long limit, CancellationToken cancellationToken)
    {
        await using var output = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, true);
        var buffer = new byte[1 << 17];
        long total = 0;
        int read;
        while ((read = await input.ReadAsync(buffer, cancellationToken)) > 0)
        {
            total += read;
            if (total > limit)
                throw new InvalidDataException("解出的内容超过声明大小。");
            await output.WriteAsync(buffer.AsMemory(0, read), cancellationToken);
        }
    }

    // ---------------------------------------------------------------- 下载

    private async Task DownloadSourceAsync(
        RuntimeItem item,
        RuntimeSource source,
        string path,
        IProgress<RuntimeProgress>? progress,
        CancellationToken cancellationToken)
    {
        using var stall = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        stall.CancelAfter(_stallTimeout);
        try
        {
            using var response = await OpenTrustedAsync(new Uri(source.Url), stall.Token);
            if (response.Content.Headers.ContentLength is { } length && length != source.Bytes)
                throw new InvalidDataException($"{source.FileName} 的远端大小与清单不符，已停止下载。");

            await using var input = await response.Content.ReadAsStreamAsync(stall.Token);
            await using var output = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, true);
            var finishedBefore = item.Sources.TakeWhile(x => x != source).Sum(x => x.Bytes);
            var buffer = new byte[1 << 17];
            long total = 0;
            var lastPercent = -1;
            int read;
            while ((read = await input.ReadAsync(buffer, stall.Token)) > 0)
            {
                stall.CancelAfter(_stallTimeout);
                total += read;
                if (total > source.Bytes)
                    throw new InvalidDataException($"{source.FileName} 超过清单大小，已停止下载。");
                await output.WriteAsync(buffer.AsMemory(0, read), stall.Token);

                var percent = (int)((finishedBefore + total) * 100 / item.DownloadBytes);
                if (percent != lastPercent)
                {
                    lastPercent = percent;
                    progress?.Report(new RuntimeProgress(item.Group, item.Version, $"正在下载 {source.FileName}", percent));
                }
            }
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            throw new TimeoutException($"下载 {source.FileName} 时连接长时间没有数据，请重试或改用本地导入。");
        }
    }

    private async Task<HttpResponseMessage> OpenTrustedAsync(Uri uri, CancellationToken cancellationToken)
    {
        for (var hop = 0; hop <= MaxRedirects; hop++)
        {
            if (!IsTrusted(uri))
                throw new InvalidDataException($"下载被重定向到不受信任的地址：{uri.Host}");

            var response = await _http.GetAsync(uri, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
            if (response.StatusCode is not (HttpStatusCode.MovedPermanently or HttpStatusCode.Found or
                HttpStatusCode.SeeOther or HttpStatusCode.TemporaryRedirect or HttpStatusCode.PermanentRedirect))
            {
                try
                {
                    return response.EnsureSuccessStatusCode();
                }
                catch
                {
                    response.Dispose();
                    throw;
                }
            }

            using (response)
            {
                var location = response.Headers.Location
                    ?? throw new InvalidDataException("下载服务器返回了无效的重定向。");
                uri = new Uri(uri, location);
            }
        }

        throw new InvalidDataException("下载重定向次数过多。");
    }

    // ---------------------------------------------------------------- 游戏目录检测与部署计划

    /// <summary>独立代理以自己的 version.dll 接管游戏，不能与 OptiScaler 代理同时存在。</summary>
    public static bool HasStandaloneProxy(string gameDirectory) =>
        !string.IsNullOrWhiteSpace(gameDirectory) &&
        File.Exists(Path.Combine(gameDirectory, ToLocal(StandaloneBackend)));

    /// <summary>Core 目录内是否为 0.4.x 的分层布局，与 AmpereMfgLoader 的判定一致。</summary>
    public static bool HasLayeredSidecar(string gameDirectory) =>
        File.Exists(Path.Combine(gameDirectory, ToLocal(SidecarBackend))) &&
        File.Exists(Path.Combine(gameDirectory, ToLocal(SidecarIni)));

    public static bool IsSidecarIni(string relative) =>
        relative.Equals(ToLocal(SidecarIni), StringComparison.OrdinalIgnoreCase);

    public async Task<Dictionary<string, RuntimeInstallState>> DetectAsync(
        string gameDirectory,
        CancellationToken cancellationToken = default)
    {
        var result = new Dictionary<string, RuntimeInstallState>();
        foreach (var group in Catalog.GroupBy(x => x.Group))
        {
            // INI 可由用户自定义，不参与版本判定
            var targets = group.SelectMany(x => x.Files).SelectMany(x => x.Targets)
                .Where(x => !x.EndsWith(".ini", StringComparison.OrdinalIgnoreCase))
                .Distinct(StringComparer.OrdinalIgnoreCase);
            var present = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var target in targets)
            {
                var path = Path.Combine(gameDirectory, ToLocal(target));
                if (File.Exists(path))
                    present[target] = await CachedHashAsync(path, cancellationToken);
            }

            var known = group.SelectMany(x => x.Files).Select(x => x.Sha256).ToHashSet();
            // 独立代理的 version.dll 可能属于别的软件，单独存在时不算已安装
            if (group.Key == StandaloneGroup && present.Count == 1 &&
                present.TryGetValue(StandaloneProxy, out var proxyHash) && !known.Contains(proxyHash))
                present.Clear();

            var match = group.FirstOrDefault(item =>
            {
                var expected = item.Files.SelectMany(f => f.Targets.Select(t => (Target: t, f.Sha256)))
                    .Where(x => !x.Target.EndsWith(".ini", StringComparison.OrdinalIgnoreCase)).ToList();
                return expected.Count == present.Count &&
                    expected.All(x => present.TryGetValue(x.Target, out var hash) && hash == x.Sha256);
            });

            result[group.Key] = match is not null
                ? new RuntimeInstallState("installed", match.Version)
                : present.Count == 0
                    ? new RuntimeInstallState("none", null)
                    : present.Values.All(known.Contains)
                        ? new RuntimeInstallState("mixed", null)
                        : new RuntimeInstallState("unknown", ReadFileVersion(gameDirectory, present.Keys.First()));
        }
        return result;
    }

    public async Task<RuntimeDeployPlan> BuildPlanAsync(
        RuntimeItem item,
        GameProfile profile,
        CancellationToken cancellationToken = default)
    {
        var plan = new RuntimeDeployPlan { Item = item };
        var directory = profile.InstallDirectory;
        if (string.IsNullOrWhiteSpace(directory) || !Directory.Exists(directory))
            plan.BlockReason = "游戏目录不存在。";
        else if (GetCacheState(item) != RuntimeCacheState.Ready)
            plan.BlockReason = "这个版本还没有下载，或缓存已损坏。";
        else if (item.IsStandalone && InstallerService.DetectManagedProxyName(profile) is { } proxy)
            plan.BlockReason = $"该游戏已安装 OptiScaler Core（{proxy}）。独立代理不能与 Core 混装，请先卸载 Core。";
        else if (!item.IsStandalone && HasStandaloneProxy(directory))
            plan.BlockReason = "该游戏已安装 SM86 独立代理，不能再部署 Core 使用的运行库。请先恢复或卸载独立代理。";
        else if (!item.IsStandalone && InstallerService.DetectManagedProxyName(profile) is null)
            plan.BlockReason = "该游戏还没有安装 OptiScaler Core。这些文件由 Core 加载，请先安装 Core。";
        if (plan.BlockReason is not null)
            return plan;

        foreach (var file in item.Files)
        {
            foreach (var target in file.Targets)
            {
                var relative = ToLocal(target);
                EnsureNoReparsePoints(directory, relative);
                plan.Files[relative] = CachedPath(item, file);
                plan.ExpectedHashes[relative] = file.Sha256;
            }
        }

        if (item.IsStandalone)
            await PlanStandaloneAsync(plan, directory, cancellationToken);
        else if (item.Group == SidecarGroup)
            await PlanSidecarAsync(plan, directory, cancellationToken);
        else if (item.Group == MfgUnlockerGroup)
            PlanMfgUnlocker(plan, directory);
        return plan;
    }

    private async Task<bool> IsKnownAsync(
        string group, string directory, string target, CancellationToken cancellationToken)
    {
        var hash = await CachedHashAsync(Path.Combine(directory, ToLocal(target)), cancellationToken);
        return Catalog.Where(x => x.Group == group).SelectMany(x => x.Files)
            .Any(x => x.Targets.Contains(target) && x.Sha256 == hash);
    }

    private async Task PlanStandaloneAsync(RuntimeDeployPlan plan, string directory, CancellationToken cancellationToken)
    {
        if (File.Exists(Path.Combine(directory, StandaloneProxy)) &&
            !await IsKnownAsync(StandaloneGroup, directory, StandaloneProxy, cancellationToken))
        {
            plan.BlockReason = "游戏目录已有来源不明的 version.dll，可能属于游戏或其他工具。请先确认并自行移走，管理器不会覆盖它。";
            return;
        }

        await PlanSwitchAsync(plan, directory, StandaloneIni, cancellationToken);
        if (plan.BlockReason is null)
            plan.Warnings.Add("独立代理是第三方自签名程序，仅支持 DX12，管理器未验证它与具体游戏的兼容性。");
    }

    /// <summary>同组切换版本：移除新版本不含的旧文件，保留用户改过的 INI。</summary>
    private async Task PlanSwitchAsync(
        RuntimeDeployPlan plan, string directory, string iniTarget, CancellationToken cancellationToken)
    {
        var group = plan.Item.Group;
        foreach (var target in Catalog.Where(x => x.Group == group).SelectMany(x => x.Files).SelectMany(x => x.Targets)
            .Where(x => x != iniTarget).Distinct(StringComparer.OrdinalIgnoreCase))
        {
            var relative = ToLocal(target);
            if (plan.Files.ContainsKey(relative) || !File.Exists(Path.Combine(directory, relative)))
                continue;
            if (!await IsKnownAsync(group, directory, target, cancellationToken))
            {
                plan.BlockReason = $"发现无法识别的旧文件 {relative}，与目标版本不配套。请先恢复或手动处理后重试。";
                return;
            }
            EnsureNoReparsePoints(directory, relative);
            plan.Remove.Add(relative);
        }

        var ini = ToLocal(iniTarget);
        var iniPath = Path.Combine(directory, ini);
        if (!plan.Files.ContainsKey(ini) || !File.Exists(iniPath) ||
            await IsKnownAsync(group, directory, iniTarget, cancellationToken))
            return;

        if (IsCoreGeneratedIni(iniPath))
        {
            plan.Warnings.Add("现有 dlssg_sm86.ini 由 Core 自动生成，格式与 0.4.x 不同，将备份后替换。");
        }
        else
        {
            plan.Files.Remove(ini);
            plan.ExpectedHashes.Remove(ini);
            plan.Keep.Add(ini);
            plan.Warnings.Add("已保留你修改过的 dlssg_sm86.ini，新版本增加的选项需要自行补充。");
        }
    }

    private async Task PlanSidecarAsync(RuntimeDeployPlan plan, string directory, CancellationToken cancellationToken)
    {
        await PlanSwitchAsync(plan, directory, SidecarIni, cancellationToken);
        if (plan.BlockReason is not null)
            return;

        await AddSidecarManifestAsync(plan, directory, cancellationToken);
        plan.Warnings.Add("需要 heokami-054 或更新的 Core 才能加载，旧版 Core 会忽略它。");
        if (!ReadSwitches(directory)("AmpereMfgUnlock"))
            plan.Warnings.Add("需要在 OptiScaler.ini 的 [DLSSG] 中设置 AmpereMfgUnlock=true 才会加载。管理器不会自动修改配置。");
        plan.Warnings.Add("仅支持 DX12 游戏和 RTX 20 / 30 系显卡。");
    }

    /// <summary>Core 凭这份记录识别它没有内置哈希的 0.4.x 版本，更新 SM86 时不必重新编译 Core。</summary>
    private async Task AddSidecarManifestAsync(RuntimeDeployPlan plan, string directory, CancellationToken cancellationToken)
    {
        var loader = plan.Item.Files.Single(x => x.Targets.Contains(SidecarLoader));
        var path = Path.Combine(EnsureItemDirectoryIsPlain(plan.Item), "dlssg_sm86.manifest");
        await File.WriteAllTextAsync(
            path, $"version={plan.Item.Version}\r\nsha256={loader.Sha256}\r\n", cancellationToken);

        var relative = ToLocal(SidecarManifest);
        EnsureNoReparsePoints(directory, relative);
        plan.Files[relative] = path;
        plan.ExpectedHashes[relative] = await HashFileAsync(path, cancellationToken);
    }

    private static void PlanMfgUnlocker(RuntimeDeployPlan plan, string directory)
    {
        var enabled = ReadSwitches(directory);
        plan.Warnings.Add("需要 heokami-054 或更新的 Core。");
        if (enabled("AmpereMfgUnlock"))
            plan.Warnings.Add("当前启用了 AmpereMfgUnlock，Core 会优先使用 SM86 / SM75，不加载 MFG-Unlocker。两者只能选一个。");
        if (!enabled("MfgUnlocker"))
            plan.Warnings.Add("需要在游戏内菜单的“MFG 解锁方案”中选择它，或在 OptiScaler.ini 的 [DLSSG] 中设置 MfgUnlocker=true。管理器不会自动修改配置。");
        plan.Warnings.Add("适用于 RTX 20 / 30 / 40 系显卡，其中 RTX 20 / 30 的支持由上游标注为实验性。");
    }

    private static Func<string, bool> ReadSwitches(string directory)
    {
        var iniPath = Path.Combine(directory, "OptiScaler.ini");
        var text = File.Exists(iniPath) ? File.ReadAllText(iniPath) : string.Empty;
        return key => Regex.IsMatch(
            text, $@"^\s*{key}\s*=\s*true\s*(;.*)?$", RegexOptions.Multiline | RegexOptions.IgnoreCase);
    }

    private static bool IsCoreGeneratedIni(string path)
    {
        // heokami-053 及更早的 Core 会生成 0.2.4 / 0.3.x 格式的 INI，按首行识别
        var first = File.ReadLines(path).FirstOrDefault() ?? string.Empty;
        return first.StartsWith("; Native 0.2.4.", StringComparison.Ordinal) ||
            first.StartsWith("; sdli1995 0.3.x native runtime.", StringComparison.Ordinal);
    }

    private static void EnsureNoReparsePoints(string root, string relative)
    {
        var current = Path.GetFullPath(root);
        foreach (var part in relative.Split(Path.DirectorySeparatorChar))
        {
            current = Path.Combine(current, part);
            if (Path.Exists(current) && File.GetAttributes(current).HasFlag(FileAttributes.ReparsePoint))
                throw new InvalidOperationException($"目标路径包含符号链接或目录联接，已拒绝写入：{current}");
        }
    }

    private string EnsureItemDirectoryIsPlain(RuntimeItem item)
    {
        EnsureNoReparsePoints(_store.DataDirectory, Path.Combine("runtimes", item.Group, item.Version));
        return ItemDirectory(item);
    }

    // ---------------------------------------------------------------- 工具

    private static string ToLocal(string target) => target.Replace('/', Path.DirectorySeparatorChar);

    private static string? ReadFileVersion(string directory, string target)
    {
        try
        {
            var version = FileVersionInfo.GetVersionInfo(Path.Combine(directory, ToLocal(target))).FileVersion;
            return string.IsNullOrWhiteSpace(version) ? null : version.Replace(',', '.').Replace(" ", "");
        }
        catch (IOException)
        {
            return null;
        }
    }

    private async Task<string> CachedHashAsync(string path, CancellationToken cancellationToken)
    {
        var info = new FileInfo(path);
        if (_hashCache.TryGetValue(path, out var cached) &&
            cached.Length == info.Length && cached.WriteTimeUtc == info.LastWriteTimeUtc)
            return cached.Sha256;

        var hash = await HashFileAsync(path, cancellationToken);
        _hashCache[path] = (info.Length, info.LastWriteTimeUtc, hash);
        return hash;
    }

    private static async Task<string> HashFileAsync(string path, CancellationToken cancellationToken)
    {
        await using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16, true);
        return await HashAsync(stream, cancellationToken);
    }

    private static async Task<string> HashAsync(Stream stream, CancellationToken cancellationToken)
    {
        stream.Position = 0;
        return Convert.ToHexString(await SHA256.HashDataAsync(stream, cancellationToken)).ToLowerInvariant();
    }

    public static bool IsX64Dll(string path)
    {
        using var stream = File.OpenRead(path);
        using var reader = new BinaryReader(stream);
        if (stream.Length < 0x100 || reader.ReadUInt16() != 0x5A4D)
            return false;
        stream.Position = 0x3C;
        var header = reader.ReadUInt32();
        if (header > stream.Length - 24)
            return false;
        stream.Position = header;
        if (reader.ReadUInt32() != 0x00004550 || reader.ReadUInt16() != 0x8664)
            return false;
        stream.Position = header + 22;
        return (reader.ReadUInt16() & 0x2000) != 0;
    }

    [GeneratedRegex(@"^[A-Za-z0-9][A-Za-z0-9._-]*$")]
    private static partial Regex SafeName();

    [GeneratedRegex("^[0-9a-f]{64}$")]
    private static partial Regex Sha256Text();
}
