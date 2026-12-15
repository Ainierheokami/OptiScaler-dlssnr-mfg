using System.Diagnostics;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.RegularExpressions;

namespace DLSS5Manager;

/// <summary>联网方式。ProxyUrl 与 Mirror 为空表示未设置；Mirror 总以 "/" 结尾。</summary>
public sealed partial record NetworkConfig(string ProxyMode, string ProxyUrl, string Mirror)
{
    public const string SystemProxy = "system";
    public const string NoProxy = "none";
    public const string CustomProxy = "custom";

    public static readonly NetworkConfig Default = new(SystemProxy, string.Empty, string.Empty);

    /// <summary>校验并规范化用户输入，无效时抛出可直接显示的错误。</summary>
    public static NetworkConfig Create(string? mode, string? proxyUrl, string? mirror)
    {
        if (mode is not (SystemProxy or NoProxy or CustomProxy))
            mode = SystemProxy;

        string proxy;
        try
        {
            proxy = NormalizeProxy(proxyUrl);
        }
        catch (InvalidOperationException) when (mode != CustomProxy)
        {
            proxy = string.Empty;
        }
        if (mode == CustomProxy && proxy.Length == 0)
            throw new InvalidOperationException("请填写代理地址，例如 http://127.0.0.1:7890。");

        return new NetworkConfig(mode, proxy, NormalizeMirror(mirror));
    }

    /// <summary>读取已保存的设置；手工改坏的值按默认处理，不影响启动。</summary>
    public static NetworkConfig FromSettings(ManagerSettings settings)
    {
        try
        {
            return Create(settings.ProxyMode, settings.ProxyUrl, settings.GitHubMirror);
        }
        catch (InvalidOperationException)
        {
            return Default;
        }
    }

    private static string NormalizeProxy(string? value)
    {
        var text = value?.Trim().TrimEnd('/') ?? string.Empty;
        if (text.Length == 0)
            return string.Empty;
        if (!text.Contains("://"))
            text = "http://" + text;
        if (text.StartsWith("socks5h://", StringComparison.OrdinalIgnoreCase))
            text = "socks5://" + text["socks5h://".Length..];

        if (text.Contains('@'))
            throw new InvalidOperationException("暂不支持需要账号密码的代理。");
        if (!Uri.TryCreate(text, UriKind.Absolute, out var uri) || uri.Host.Length == 0 ||
            uri.Scheme is not ("http" or "socks5" or "socks4" or "socks4a") ||
            uri.PathAndQuery.Trim('/').Length > 0 || !ExplicitPort().IsMatch(text) || uri.Port <= 0)
            throw new InvalidOperationException("代理地址无效。请填写带端口的 HTTP 或 SOCKS5 地址，例如 http://127.0.0.1:7890。");
        return text;
    }

    private static string NormalizeMirror(string? value)
    {
        var text = value?.Trim() ?? string.Empty;
        if (text.Length == 0)
            return string.Empty;
        if (!text.Contains("://"))
            text = "https://" + text;
        if (!Uri.TryCreate(text, UriKind.Absolute, out var uri) || uri.Scheme != Uri.UriSchemeHttps ||
            uri.Host.Length == 0 || uri.UserInfo.Length > 0 || uri.Query.Length > 0 || uri.Fragment.Length > 0 ||
            NetworkService.IsTrusted(uri))
            throw new InvalidOperationException("加速地址无效。请填写 https:// 开头的镜像地址，例如 https://gh-proxy.com/。");
        return uri.AbsoluteUri.TrimEnd('/') + "/";
    }

    [GeneratedRegex(@":\d{1,5}$")]
    private static partial Regex ExplicitPort();
}

public sealed record DownloadRequest(string Name, string Url, string Path, long Bytes, string? Sha256)
{
    public TimeSpan StallTimeout { get; init; } = TimeSpan.FromSeconds(60);
    public Action<long, long>? OnReceived { get; init; }
    public Action<string>? OnNotice { get; init; }
}

public sealed record NetworkCheck(string Name, bool Ok, string Detail);

/// <summary>管理器唯一的联网出口：统一处理代理、GitHub 下载加速、可信主机和 SHA-256 校验。</summary>
public static class NetworkService
{
    // 2026-12-15 实测可用。均为第三方服务，内容只有通过 SHA-256 校验后才会使用
    public static readonly IReadOnlyList<string> MirrorPresets =
    [
        "https://gh-proxy.com/",
        "https://gh-proxy.org/",
        "https://ghfast.top/"
    ];

    private const int MaxRedirects = 5;
    private static readonly TimeSpan AddressTimeout = TimeSpan.FromSeconds(4);
    private static readonly TimeSpan MirrorStallTimeout = TimeSpan.FromSeconds(20);

    // 直连下载与每一跳重定向都只允许落在这些主机上
    private static readonly HashSet<string> TrustedHosts = new(StringComparer.OrdinalIgnoreCase)
    {
        "github.com",
        "raw.githubusercontent.com",
        "objects.githubusercontent.com",
        "release-assets.githubusercontent.com"
    };

    private static volatile NetworkConfig _current = NetworkConfig.Default;

    public static NetworkConfig Current
    {
        get => _current;
        set => _current = value;
    }

    public static bool IsTrusted(Uri uri) =>
        uri.Scheme == Uri.UriSchemeHttps && uri.IsDefaultPort && string.IsNullOrEmpty(uri.UserInfo) &&
        TrustedHosts.Contains(uri.Host);

    /// <summary>config 为空时跟随 Current，保存设置后无需重建客户端。</summary>
    public static SocketsHttpHandler CreateHandler(bool followRedirects, NetworkConfig? config = null) => new()
    {
        AllowAutoRedirect = followRedirects,
        ConnectTimeout = TimeSpan.FromSeconds(20),
        ConnectCallback = ConnectAsync,
        Proxy = new ConfiguredProxy(config),
        UseProxy = true
    };

    /// <summary>
    /// 逐个尝试域名的全部地址。GitHub 下载域名有多个 IP，部分网络下只有个别不通，
    /// 默认行为会在第一个不通的地址上耗尽整个连接时限。
    /// </summary>
    private static async ValueTask<Stream> ConnectAsync(
        SocketsHttpConnectionContext context, CancellationToken cancellationToken)
    {
        var addresses = await Dns.GetHostAddressesAsync(context.DnsEndPoint.Host, cancellationToken);
        Exception? failure = null;
        foreach (var address in addresses)
        {
            var socket = new Socket(address.AddressFamily, SocketType.Stream, ProtocolType.Tcp) { NoDelay = true };
            using var attempt = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            attempt.CancelAfter(AddressTimeout);
            try
            {
                await socket.ConnectAsync(address, context.DnsEndPoint.Port, attempt.Token);
                return new NetworkStream(socket, true);
            }
            catch (Exception ex)
            {
                socket.Dispose();
                cancellationToken.ThrowIfCancellationRequested();
                failure = ex is OperationCanceledException ? new SocketException((int)SocketError.TimedOut) : ex;
            }
        }

        throw failure ?? new SocketException((int)SocketError.HostNotFound);
    }

    public static HttpClient CreateClient(HttpMessageHandler handler, TimeSpan timeout)
    {
        var client = new HttpClient(handler) { Timeout = timeout };
        client.DefaultRequestHeaders.UserAgent.Add(new ProductInfoHeaderValue("DLSS5Manager", ManagerVersionInfo.Current));
        return client;
    }

    /// <summary>下载 GitHub 文件。设置了加速且有 SHA-256 时先走镜像，失败或校验不符再回到直连。</summary>
    public static async Task DownloadAsync(HttpClient http, DownloadRequest request, CancellationToken cancellationToken)
    {
        var mirror = Current.Mirror;
        if (mirror.Length > 0 && request.Sha256 is null)
        {
            request.OnNotice?.Invoke($"{request.Name} 没有可核对的 SHA-256，不使用下载加速。");
        }
        else if (mirror.Length > 0)
        {
            try
            {
                await TransferAsync(http, request, mirror, cancellationToken);
                return;
            }
            catch (Exception ex) when (!cancellationToken.IsCancellationRequested &&
                ex is HttpRequestException or IOException or InvalidDataException or TimeoutException)
            {
                request.OnNotice?.Invoke($"下载加速不可用，改用 GitHub 直连：{Describe(ex)}");
            }
        }

        await TransferAsync(http, request, null, cancellationToken);
    }

    private static async Task TransferAsync(
        HttpClient http, DownloadRequest request, string? mirror, CancellationToken cancellationToken)
    {
        var stallTimeout = mirror is not null && request.StallTimeout > MirrorStallTimeout
            ? MirrorStallTimeout
            : request.StallTimeout;
        using var stall = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        stall.CancelAfter(stallTimeout);
        try
        {
            using var response = await OpenAsync(http, request.Url, mirror, stall.Token);
            if (request.Bytes > 0 && response.Content.Headers.ContentLength is { } length && length != request.Bytes)
                throw new InvalidDataException($"{request.Name} 的远端大小与登记的不符，已停止下载。");

            var expected = request.Bytes > 0 ? request.Bytes : response.Content.Headers.ContentLength ?? 0;
            await using var input = await response.Content.ReadAsStreamAsync(stall.Token);
            await using var output = new FileStream(
                request.Path, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, true);
            using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            var buffer = new byte[1 << 17];
            long total = 0;
            int read;
            while ((read = await input.ReadAsync(buffer, stall.Token)) > 0)
            {
                stall.CancelAfter(stallTimeout);
                total += read;
                if (request.Bytes > 0 && total > request.Bytes)
                    throw new InvalidDataException($"{request.Name} 超过登记的大小，已停止下载。");
                hash.AppendData(buffer, 0, read);
                await output.WriteAsync(buffer.AsMemory(0, read), stall.Token);
                request.OnReceived?.Invoke(total, expected);
            }

            if ((request.Bytes > 0 && total != request.Bytes) ||
                (request.Sha256 is not null &&
                 !string.Equals(Convert.ToHexString(hash.GetHashAndReset()), request.Sha256, StringComparison.OrdinalIgnoreCase)))
                throw new InvalidDataException($"{request.Name} 的大小或 SHA-256 与登记的不符，已丢弃。");
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            throw new TimeoutException($"下载 {request.Name} 时连接长时间没有数据。");
        }
    }

    /// <summary>逐跳校验重定向，因此 http 不能自动跟随重定向。</summary>
    private static async Task<HttpResponseMessage> OpenAsync(
        HttpClient http, string url, string? mirror, CancellationToken cancellationToken)
    {
        var original = new Uri(url);
        if (!IsTrusted(original))
            throw new InvalidDataException($"下载地址不受信任：{original.Host}");
        var mirrorUri = mirror is null ? null : new Uri(mirror);
        var uri = mirror is null ? original : new Uri(mirror + url);

        for (var hop = 0; hop <= MaxRedirects; hop++)
        {
            var onMirror = mirrorUri is not null && uri.Scheme == Uri.UriSchemeHttps &&
                uri.Authority == mirrorUri.Authority && uri.UserInfo.Length == 0;
            if (!onMirror && !IsTrusted(uri))
                throw new InvalidDataException($"下载被重定向到不受信任的地址：{uri.Host}");

            var response = await http.GetAsync(uri, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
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

    /// <summary>用尚未保存的设置试连，只读取响应头，不保存文件。</summary>
    public static async Task<IReadOnlyList<NetworkCheck>> TestAsync(
        NetworkConfig config, string apiUrl, string sampleUrl, long sampleBytes)
    {
        using var api = CreateClient(CreateHandler(true, config), TimeSpan.FromSeconds(20));
        using var files = CreateClient(CreateHandler(false, config), TimeSpan.FromSeconds(20));

        async Task<NetworkCheck> Check(string name, Func<CancellationToken, Task> action)
        {
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(20));
            var watch = Stopwatch.StartNew();
            try
            {
                await action(timeout.Token);
                return new NetworkCheck(name, true, $"{watch.ElapsedMilliseconds} ms");
            }
            catch (Exception ex)
            {
                return new NetworkCheck(name, false, Describe(ex));
            }
        }

        async Task Open(string? mirror, CancellationToken token)
        {
            using var response = await OpenAsync(files, sampleUrl, mirror, token);
            if (response.Content.Headers.ContentLength is { } length && length != sampleBytes)
                throw new InvalidDataException("返回的内容不是所请求的文件");
        }

        var checks = new List<Task<NetworkCheck>>
        {
            Check("检查更新（GitHub 接口）", async token =>
            {
                using var response = await api.GetAsync(apiUrl, HttpCompletionOption.ResponseHeadersRead, token);
                response.EnsureSuccessStatusCode();
            }),
            Check("下载文件（GitHub 直连）", token => Open(null, token))
        };
        if (config.Mirror.Length > 0)
            checks.Add(Check($"下载文件（{new Uri(config.Mirror).Host}）", token => Open(config.Mirror, token)));
        return await Task.WhenAll(checks);
    }

    public static bool IsNetworkError(Exception ex) =>
        ex is HttpRequestException or TimeoutException or HttpIOException or OperationCanceledException;

    public static string Describe(Exception ex) => ex switch
    {
        HttpRequestException { StatusCode: HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests } =>
            "服务器拒绝了请求，可能是访问过于频繁，请稍后再试",
        HttpRequestException { StatusCode: { } code } => $"服务器返回 {(int)code}",
        HttpRequestException { HttpRequestError: HttpRequestError.NameResolutionError } => "无法解析域名",
        HttpRequestException { HttpRequestError: HttpRequestError.ProxyTunnelError } => "代理拒绝了连接",
        HttpRequestException { HttpRequestError: HttpRequestError.SecureConnectionError } => "无法建立安全连接",
        HttpRequestException => "无法连接服务器或代理",
        OperationCanceledException => "连接超时",
        _ => ex.Message
    };

    private sealed class ConfiguredProxy(NetworkConfig? config) : IWebProxy
    {
        public ICredentials? Credentials
        {
            get => Mode == NetworkConfig.SystemProxy ? HttpClient.DefaultProxy.Credentials : null;
            set { }
        }

        private NetworkConfig Config => config ?? Current;
        private string Mode => Config.ProxyMode;

        public Uri? GetProxy(Uri destination)
        {
            var active = Config;
            return active.ProxyMode switch
            {
                NetworkConfig.CustomProxy => destination.IsLoopback ? null : new Uri(active.ProxyUrl),
                NetworkConfig.NoProxy => null,
                _ => HttpClient.DefaultProxy.GetProxy(destination)
            };
        }

        public bool IsBypassed(Uri host) => Mode == NetworkConfig.SystemProxy
            ? HttpClient.DefaultProxy.IsBypassed(host)
            : GetProxy(host) is null;
    }
}
