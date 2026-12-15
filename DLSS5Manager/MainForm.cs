using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace DLSS5Manager;

public sealed class MainForm : Form
{
    private const int WmNcLButtonDown = 0x00A1;
    private const int WmNcActivate = 0x0086;
    private const int HtCaption = 2;
    private const int ResizeEdge = 5;
    private const int DwmwaUseImmersiveDarkMode = 20;
    private const int DwmwaWindowCornerPreference = 33;
    private const int DwmwcpRound = 2;
    private const int DwmwaBorderColor = 34;
    private const int DwmwaCaptionColor = 35;
    private const string WebHostName = "dlss5.local";

    [StructLayout(LayoutKind.Sequential)]
    private struct Margins
    {
        public int Left;
        public int Right;
        public int Top;
        public int Bottom;
    }

    [DllImport("user32.dll")]
    private static extern bool ReleaseCapture();

    [DllImport("user32.dll")]
    private static extern nint SendMessage(nint hWnd, int message, nint wParam, nint lParam);

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(nint hwnd, int attribute, ref int value, int valueSize);

    [DllImport("dwmapi.dll")]
    private static extern int DwmExtendFrameIntoClientArea(nint hwnd, ref Margins margins);

    private readonly AppStore _store = new();
    private readonly ManagerSettings _settings;
    private readonly List<string> _logs = [];
    private readonly JsonSerializerOptions _jsonOptions = new(JsonSerializerDefaults.Web);
    private readonly WebView2 _webView = new();
    private readonly List<ResizeGrip> _resizeGrips = [];
    private PackageInfo? _package;
    private List<CorePackageEntry> _cores = [];
    private List<DlssNrEntry> _dlssNrs = [];
    private List<DiscoveredDlssNrFile> _scannedDlssNrs = [];
    private ReleaseUpdateInfo? _latestRelease;
    private string? _selectedGameId;
    private string? _localWorkspaceCoreRoot;
    private bool _busy;
    private bool _webReady;
    private bool _startupLoaded;
    private FormWindowState _lastWindowState = FormWindowState.Normal;
    private string? _lastDiagnosticsPath;
    private string? _lastDiagnosticsGame;
    private readonly RuntimeService _runtimes;
    private readonly RuntimeDownloadQueue _runtimeDownloads;
    private int _runtimeDownloadsDone;
    private int _runtimeDownloadsFailed;
    private Dictionary<string, RuntimeInstallState> _runtimeInstalls = [];
    private string? _runtimeInstallsGameId;
    private CancellationTokenSource? _runtimeOperation;
    private CancellationTokenSource? _runtimeDetection;
    private Task _runtimeDetectionTask = Task.CompletedTask;

    public MainForm()
    {
        _settings = _store.Load();
        NetworkService.Current = NetworkConfig.FromSettings(_settings);
        _runtimes = new RuntimeService(_store);
        _runtimes.CleanStaging();
        _runtimeDownloads = new RuntimeDownloadQueue(
            (item, progress, token) => _runtimes.DownloadAsync(item, progress, token));
        _runtimeDownloads.Changed += PostRuntimeDownloads;
        _runtimeDownloads.Finished += OnRuntimeDownloadFinished;
        BuildUi();
        FormClosed += (_, _) =>
        {
            _runtimeDownloads.CancelAll();
            SaveSettings();
        };
        Shown += async (_, _) => await InitializeWebViewAsync();
    }

    private void BuildUi()
    {
        Text = $"DLSS 5 Manager v{ManagerVersionInfo.Current}";
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96F, 96F);
        MinimumSize = new Size(960, 680);
        ClientSize = new Size(1320, 860);
        BackColor = Color.FromArgb(12, 14, 20);
        FormBorderStyle = FormBorderStyle.None;
        try
        {
            Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? Icon;
        }
        catch
        {
            // Ignore missing icon.
        }
        MaximizeBox = true;
        MinimizeBox = true;
        ResizeRedraw = true;

        _webView.Dock = DockStyle.Fill;
        _webView.DefaultBackgroundColor = BackColor;
        Controls.Add(_webView);
        CreateResizeGrips();
        Resize += (_, _) =>
        {
            LayoutResizeGrips();
            if (_lastWindowState != WindowState)
            {
                _lastWindowState = WindowState;
                PushState();
            }
        };
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        ApplyWindowChrome();
    }

    private void ApplyWindowChrome()
    {
        try
        {
            var darkMode = 1;
            var corner = DwmwcpRound;
            var bgColor = ToColorRef(Color.FromArgb(12, 14, 20));
            var margins = new Margins { Left = 0, Right = 0, Top = 1, Bottom = 0 };

            DwmSetWindowAttribute(Handle, DwmwaUseImmersiveDarkMode, ref darkMode, sizeof(int));
            DwmSetWindowAttribute(Handle, DwmwaWindowCornerPreference, ref corner, sizeof(int));
            DwmSetWindowAttribute(Handle, DwmwaBorderColor, ref bgColor, sizeof(int));
            DwmSetWindowAttribute(Handle, DwmwaCaptionColor, ref bgColor, sizeof(int));
            DwmExtendFrameIntoClientArea(Handle, ref margins);
        }
        catch
        {
            // Older Windows versions do not expose all DWM attributes.
        }
    }

    private static int ToColorRef(Color color) => color.R | (color.G << 8) | (color.B << 16);

    private void CreateResizeGrips()
    {
        AddResizeGrip(ResizeDirection.Top, Cursors.SizeNS);
        AddResizeGrip(ResizeDirection.Bottom, Cursors.SizeNS);
        AddResizeGrip(ResizeDirection.Left, Cursors.SizeWE);
        AddResizeGrip(ResizeDirection.Right, Cursors.SizeWE);
        AddResizeGrip(ResizeDirection.TopLeft, Cursors.SizeNWSE);
        AddResizeGrip(ResizeDirection.TopRight, Cursors.SizeNESW);
        AddResizeGrip(ResizeDirection.BottomLeft, Cursors.SizeNESW);
        AddResizeGrip(ResizeDirection.BottomRight, Cursors.SizeNWSE);
        LayoutResizeGrips();
    }

    private void AddResizeGrip(ResizeDirection direction, Cursor cursor)
    {
        var grip = new ResizeGrip(direction, cursor, BackColor);
        _resizeGrips.Add(grip);
        Controls.Add(grip);
        grip.BringToFront();
    }

    private void LayoutResizeGrips()
    {
        var isNormal = WindowState == FormWindowState.Normal;
        var width = ClientSize.Width;
        var height = ClientSize.Height;
        var size = ResizeEdge;

        foreach (var grip in _resizeGrips)
        {
            grip.Visible = isNormal && width > 0 && height > 0;
            if (!grip.Visible)
                continue;

            grip.Bounds = grip.Direction switch
            {
                ResizeDirection.Top => new Rectangle(size, 0, Math.Max(0, width - size * 2), size),
                ResizeDirection.Bottom => new Rectangle(size, Math.Max(0, height - size), Math.Max(0, width - size * 2), size),
                ResizeDirection.Left => new Rectangle(0, size, size, Math.Max(0, height - size * 2)),
                ResizeDirection.Right => new Rectangle(Math.Max(0, width - size), size, size, Math.Max(0, height - size * 2)),
                ResizeDirection.TopLeft => new Rectangle(0, 0, size, size),
                ResizeDirection.TopRight => new Rectangle(Math.Max(0, width - size), 0, size, size),
                ResizeDirection.BottomLeft => new Rectangle(0, Math.Max(0, height - size), size, size),
                ResizeDirection.BottomRight => new Rectangle(Math.Max(0, width - size), Math.Max(0, height - size), size, size),
                _ => Rectangle.Empty
            };
        }
    }

    private async Task InitializeWebViewAsync()
    {
        try
        {
            var webRoot = ResolveWebRoot();
            var userDataFolder = Path.Combine(_store.DataDirectory, "webview");
            Directory.CreateDirectory(userDataFolder);
            var environment = await CoreWebView2Environment.CreateAsync(null, userDataFolder);
            await _webView.EnsureCoreWebView2Async(environment);

            var core = _webView.CoreWebView2;
            core.Settings.AreDefaultContextMenusEnabled = true;
            core.Settings.AreDevToolsEnabled = false;
            core.Settings.IsGeneralAutofillEnabled = false;
            core.Settings.IsPasswordAutosaveEnabled = false;
            core.Settings.IsStatusBarEnabled = false;
            core.Settings.IsZoomControlEnabled = false;
            core.SetVirtualHostNameToFolderMapping(
                WebHostName,
                webRoot,
                CoreWebView2HostResourceAccessKind.Allow);
            core.WebMessageReceived += WebView_WebMessageReceived;
            core.NavigationCompleted += WebView_NavigationCompleted;
            core.Navigate($"https://{WebHostName}/index.html");
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                this,
                $"无法启动界面渲染组件。请确认系统已安装 Microsoft Edge WebView2 Runtime。\n\n{ex.Message}",
                "DLSS5 Manager 启动失败",
                MessageBoxButtons.OK,
                MessageBoxIcon.Error);
            Close();
        }
    }

    private async void WebView_NavigationCompleted(object? sender, CoreWebView2NavigationCompletedEventArgs e)
    {
        if (!e.IsSuccess || _startupLoaded)
            return;

        _webReady = true;
        _startupLoaded = true;
        PushState();
        await LoadLibrariesAndStartupAsync();
    }

    private void WebView_WebMessageReceived(object? sender, CoreWebView2WebMessageReceivedEventArgs e)
    {
        _ = HandleWebMessageAsync(e.WebMessageAsJson);
    }

    private async Task HandleWebMessageAsync(string json)
    {
        try
        {
            using var document = JsonDocument.Parse(json);
            var root = document.RootElement;
            var type = root.TryGetProperty("type", out var typeElement)
                ? typeElement.GetString()
                : null;

            var mutatesFiles = type is "selectPackage" or "selectPackageFolder" or "importLocalCore"
                or "downloadLatest" or "checkUpdates" or "selfUpdateManager"
                or "switchCore" or "deleteCore"
                or "importDlssNr" or "scanSystemDlssNr" or "importScannedDlssNr" or "selectDlssNr" or "deleteDlssNr"
                or "deployDlssNrOnly"
                or "installCurrent" or "installAll" or "restore" or "uninstall" or "pruneBackups"
                or "removeGame" or "setProxy" or "collectDiagnostics"
                or "runtimeImport" or "runtimeVerify" or "runtimeDelete"
                or "runtimePlan" or "runtimeDeploy";
            // 后台检测会打开游戏目录里的 DLL，写入前必须先停下
            if (mutatesFiles && !_busy)
                await StopRuntimeDetectionAsync();
            if (_busy && mutatesFiles)
            {
                PostToast("info", "正在处理上一个操作，请稍候。");
                return;
            }

            switch (type)
            {
                case "ready":
                    PushState();
                    break;
                case "selectGame":
                    _selectedGameId = ReadString(root, "gameId");
                    PushState();
                    break;
                case "addGame":
                    AddGame();
                    break;
                case "removeGame":
                    RemoveGame(ReadString(root, "gameId"));
                    break;
                case "selectPackage":
                    await SelectPackageAsync(false);
                    break;
                case "selectPackageFolder":
                    await SelectPackageAsync(true);
                    break;
                case "importLocalCore":
                    await ImportLocalWorkspaceCoreAsync();
                    break;
                case "switchCore":
                    SwitchCore(ReadString(root, "coreId"));
                    break;
                case "deleteCore":
                    DeleteCore(ReadString(root, "coreId"));
                    break;
                case "downloadLatest":
                    await DownloadLatestAsync();
                    break;
                case "checkUpdates":
                    await CheckUpdatesAsync();
                    break;
                case "selfUpdateManager":
                    await SelfUpdateManagerAsync();
                    break;
                case "importDlssNr":
                    await ImportDlssNrFileAsync();
                    break;
                case "scanSystemDlssNr":
                    await ScanSystemDlssNrAsync();
                    break;
                case "importScannedDlssNr":
                    await ImportScannedDlssNrAsync(ReadString(root, "path"), ReadString(root, "sourceKind"));
                    break;
                case "selectDlssNr":
                    SelectDlssNr(ReadString(root, "dlssNrId"));
                    break;
                case "deleteDlssNr":
                    DeleteDlssNr(ReadString(root, "dlssNrId"));
                    break;
                case "deployDlssNrOnly":
                    await DeployDlssNrOnlyAsync(ReadString(root, "gameId"));
                    break;
                case "runtimeDownload":
                    QueueRuntimeDownloads(root);
                    break;
                case "runtimeImport":
                    await ImportRuntimeAsync(ReadString(root, "group"), ReadString(root, "version"));
                    break;
                case "runtimeVerify":
                    await VerifyRuntimeAsync(ReadString(root, "group"), ReadString(root, "version"));
                    break;
                case "runtimeDelete":
                    DeleteRuntime(ReadString(root, "group"), ReadString(root, "version"));
                    break;
                case "runtimePlan":
                    await PlanRuntimeAsync(ReadString(root, "gameId"), ReadString(root, "group"), ReadString(root, "version"));
                    break;
                case "runtimeDeploy":
                    await DeployRuntimeAsync(ReadString(root, "gameId"), ReadString(root, "group"), ReadString(root, "version"));
                    break;
                case "runtimeCancel":
                    CancelRuntime(root);
                    break;
                case "saveNetwork":
                    SaveNetwork(ReadNetworkConfig(root));
                    break;
                case "testNetwork":
                    await TestNetworkAsync(root);
                    break;
                case "setProxy":
                    SetProxy(ReadString(root, "gameId"), ReadString(root, "proxyName"));
                    break;
                case "openFolder":
                    OpenFolder(ReadString(root, "gameId"));
                    break;
                case "installCurrent":
                    await InstallCurrentAsync(ReadString(root, "gameId"));
                    break;
                case "installAll":
                    await InstallAllAsync();
                    break;
                case "restore":
                    await RestoreAsync(ReadString(root, "gameId"));
                    break;
                case "uninstall":
                    await UninstallAsync(ReadString(root, "gameId"));
                    break;
                case "pruneBackups":
                    await PruneBackupsAsync(ReadString(root, "gameId"));
                    break;
                case "collectDiagnostics":
                    await CollectDiagnosticsAsync(
                        ReadString(root, "gameId"),
                        ReadInt(root, "eventHours", 24),
                        ReadBool(root, "includeDumps", true),
                        ReadBool(root, "configureLocalDumps", false));
                    break;
                case "revealDiagnostics":
                    RevealDiagnostics();
                    break;
                case "clearLog":
                    _logs.Clear();
                    PushState();
                    break;
                case "windowControl":
                    HandleWindowControl(ReadString(root, "action"));
                    break;
                case "windowDrag":
                    BeginWindowDrag();
                    break;
            }

            if (mutatesFiles || type is "selectGame" or "addGame")
                StartRuntimeDetection();
        }
        catch (Exception ex)
        {
            PostToast("error", ex.Message);
        }
    }

    private string ResolveWebRoot()
    {
        var candidates = new[]
        {
            Path.Combine(AppContext.BaseDirectory, "web"),
            Path.Combine(AppContext.BaseDirectory, "WebUi", "dist"),
            Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "WebUi", "dist"))
        };

        var root = candidates.FirstOrDefault(path => File.Exists(Path.Combine(path, "index.html")));
        return root ?? throw new DirectoryNotFoundException("找不到 Element Plus 界面文件。请重新构建 DLSS5 Manager。");
    }

    private async Task LoadLibrariesAndStartupAsync()
    {
        _localWorkspaceCoreRoot = LibraryService.FindLocalWorkspaceCoreRoot();
        _cores = LibraryService.GetCores(_store);
        _dlssNrs = LibraryService.GetDlssNrs(_store);

        // 1. 若管理器同级随包附带离线 Core（packages/），优先扫描入库并记录是否有新随包加入
        CorePackageEntry? bundledImported = null;
        var bundledDirectories = new[]
        {
            Path.Combine(AppContext.BaseDirectory, "packages"),
            Path.Combine(AppContext.BaseDirectory, "..", "packages")
        };
        foreach (var bundledRoot in bundledDirectories.Where(Directory.Exists))
        {
            try
            {
                var loaded = await PackageService.LoadFromPathAsync(bundledRoot);
                var hadCoreBefore = _cores.Any(x => string.Equals(x.Id, loaded.Id, StringComparison.OrdinalIgnoreCase));
                var entry = await LibraryService.ImportCoreAsync(_store, loaded, "随包离线 Core");
                _cores = LibraryService.GetCores(_store);
                if (!hadCoreBefore)
                {
                    bundledImported = entry;
                    AppendLog($"已自动导入随包离线 Core：{loaded.DisplayName}");
                }
            }
            catch
            {
                // Ignore empty or non-core packages folder.
            }
        }

        // 2. 若库仍为空且存在旧版记住的路径，迁移入库（标注为历史迁移）
        if (_cores.Count == 0 && !string.IsNullOrWhiteSpace(_settings.LastPackagePath) && Path.Exists(_settings.LastPackagePath))
        {
            try
            {
                var loaded = await PackageService.LoadFromPathAsync(_settings.LastPackagePath);
                await LibraryService.ImportCoreAsync(_store, loaded, "历史迁移");
                _cores = LibraryService.GetCores(_store);
                AppendLog($"已从历史路径迁移 Core：{loaded.DisplayName}");
            }
            catch
            {
                // Skip invalid historical paths.
            }
        }

        // 3. 若本次新发现了随包离线 Core，优先切换为它；否则延续上次选中的版本
        CorePackageEntry? selectedCore = bundledImported;
        if (selectedCore is null && !string.IsNullOrWhiteSpace(_settings.SelectedCoreId))
            selectedCore = _cores.FirstOrDefault(x => string.Equals(x.Id, _settings.SelectedCoreId, StringComparison.OrdinalIgnoreCase));
        selectedCore ??= _cores.FirstOrDefault();

        if (selectedCore is not null)
        {
            try
            {
                _package = LibraryService.ToPackageInfo(selectedCore);
                _settings.SelectedCoreId = selectedCore.Id;
                _settings.LastPackagePath = _package.RootDirectory;
                SaveSettings();
                ReportPackageWarnings(_package);
                AppendLog($"当前 Core：{_package.DisplayName}（{selectedCore.SourceLabel}）");
            }
            catch
            {
                _package = null;
            }
        }

        if (_settings.SelectedDlssNrId is not null &&
            _dlssNrs.All(x => !string.Equals(x.Id, _settings.SelectedDlssNrId, StringComparison.OrdinalIgnoreCase)))
        {
            _settings.SelectedDlssNrId = null;
            SaveSettings();
        }

        RefreshGameList();
        if (_package is null)
            AppendLog("尚未载入 Core 核心包。可导入本地 ZIP/目录、工作区构建产物或从 GitHub 下载。");
        StartRuntimeDetection();
    }

    private async Task SelectPackageAsync(bool folder)
    {
        string? selectedPath = null;
        if (folder)
        {
            using var folderDialog = new FolderBrowserDialog
            {
                Description = "选择已解压的 OptiScaler 包目录",
                UseDescriptionForTitle = true,
                ShowNewFolderButton = false
            };
            if (folderDialog.ShowDialog(this) == DialogResult.OK)
                selectedPath = folderDialog.SelectedPath;
        }
        else
        {
            using var fileDialog = new OpenFileDialog
            {
                Filter = "OptiScaler 包 (*.zip)|*.zip|所有文件 (*.*)|*.*",
                Title = "选择 OptiScaler ZIP 包",
                CheckFileExists = true,
                Multiselect = false,
                RestoreDirectory = true
            };
            if (fileDialog.ShowDialog(this) == DialogResult.OK)
                selectedPath = fileDialog.FileName;
        }
        if (selectedPath is null)
            return;

        await LoadAndImportPackageAsync(selectedPath, folder ? "本地目录" : "本地 ZIP");
    }

    private async Task ImportLocalWorkspaceCoreAsync()
    {
        _localWorkspaceCoreRoot = LibraryService.FindLocalWorkspaceCoreRoot();
        if (string.IsNullOrWhiteSpace(_localWorkspaceCoreRoot))
        {
            PostToast("warning", "未在当前目录上级找到已编译的 x64\\Release\\a 或 release\\core 产物。");
            return;
        }
        await LoadAndImportPackageAsync(_localWorkspaceCoreRoot, "本地构建产物");
    }

    private async Task LoadAndImportPackageAsync(string path, string sourceLabel)
    {
        SetBusy(true);
        try
        {
            var loaded = await PackageService.LoadFromPathAsync(path);
            var entry = await LibraryService.ImportCoreAsync(_store, loaded, sourceLabel);
            _cores = LibraryService.GetCores(_store);
            _package = LibraryService.ToPackageInfo(entry);
            _settings.SelectedCoreId = entry.Id;
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            ReportPackageWarnings(_package);
            RefreshGameList();
            AppendLog($"已入库并启用 Core：{_package.DisplayName}（SHA256: {entry.OptiScalerSha256[..8]}）");
            PostToast("success", $"已切换到 Core {_package.Version}");
        }
        catch (Exception ex)
        {
            ReportError("导入 OptiScaler Core 失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void SwitchCore(string? coreId)
    {
        if (string.IsNullOrWhiteSpace(coreId))
            return;
        var entry = _cores.FirstOrDefault(x => string.Equals(x.Id, coreId, StringComparison.OrdinalIgnoreCase));
        if (entry is null)
            return;

        try
        {
            _package = LibraryService.ToPackageInfo(entry);
            _settings.SelectedCoreId = entry.Id;
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            ReportPackageWarnings(_package);
            RefreshGameList();
            AppendLog($"已切换当前 Core：{_package.DisplayName}（{entry.SourceLabel}）");
            PostToast("success", $"当前 Core：{_package.Version}");
        }
        catch (Exception ex)
        {
            ReportError("切换 Core 失败", ex);
        }
    }

    private void DeleteCore(string? coreId)
    {
        if (string.IsNullOrWhiteSpace(coreId))
            return;

        LibraryService.DeleteCore(_store, coreId);
        _cores = LibraryService.GetCores(_store);
        if (string.Equals(_settings.SelectedCoreId, coreId, StringComparison.OrdinalIgnoreCase))
        {
            var next = _cores.FirstOrDefault();
            _settings.SelectedCoreId = next?.Id;
            _package = next is not null ? LibraryService.ToPackageInfo(next) : null;
            _settings.LastPackagePath = _package?.RootDirectory;
            SaveSettings();
        }
        RefreshGameList();
        AppendLog($"已从核心库移除：{coreId}");
        PostToast("success", "已删除指定的 Core 版本");
    }

    private async Task DownloadLatestAsync()
    {
        SetBusy(true);
        try
        {
            var progress = new Progress<string>(AppendLog);
            var loaded = await PackageService.DownloadLatestAsync(_settings.GitHubApiUrl, progress);
            var entry = await LibraryService.ImportCoreAsync(_store, loaded, "GitHub Release");
            _cores = LibraryService.GetCores(_store);
            _package = LibraryService.ToPackageInfo(entry);
            _settings.SelectedCoreId = entry.Id;
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            ReportPackageWarnings(_package);
            RefreshGameList();
            AppendLog($"已下载并入库 Core：{_package.DisplayName}");
            PostToast("success", $"已准备 {_package.DisplayName}");
        }
        catch (Exception ex)
        {
            ReportError("下载最新 Core 失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task CheckUpdatesAsync()
    {
        SetBusy(true);
        try
        {
            AppendLog("正在检查 GitHub 最新 Release（Core 与 DLSS5Manager 各自最新版本）...");
            _latestRelease = await PackageService.CheckLatestReleaseAsync(_settings.GitHubApiUrl);
            var remoteMgr = _latestRelease.RemoteManagerVersion ?? "未发布";
            var remoteCore = _latestRelease.RemoteCoreVersion ?? "未发布";
            AppendLog($"远端版本（{_latestRelease.TagName}）| Core：{remoteCore} | Manager：{remoteMgr}（本机 v{ManagerVersionInfo.Current}）");
            PushState();
            PostToast(
                _latestRelease.HasManagerUpdate ? "warning" : "info",
                _latestRelease.HasManagerUpdate
                    ? $"发现新版 DLSS5Manager v{remoteMgr}（远端 Core：{remoteCore}）"
                    : $"已同步远端版本 | Core：{remoteCore} | Manager：{remoteMgr}");
        }
        catch (Exception ex)
        {
            ReportError("检查更新失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task SelfUpdateManagerAsync()
    {
        if (_runtimeDownloads.IsActive)
        {
            PostToast("info", "还有运行库正在下载，升级会重启管理器。请等待下载完成或先取消。");
            return;
        }

        SetBusy(true);
        try
        {
            _latestRelease ??= await PackageService.CheckLatestReleaseAsync(_settings.GitHubApiUrl);
            if (string.IsNullOrWhiteSpace(_latestRelease.ManagerDownloadUrl))
                throw new InvalidOperationException("当前 GitHub Release 中没有找到 DLSS5Manager 更新包（DLSS5Manager-*.zip）。");

            var progress = new Progress<string>(AppendLog);
            await LibraryService.LaunchSelfUpdateAsync(_latestRelease, progress);
            PostToast("success", "更新已下载，管理器即将自动重启升级...");
            await Task.Delay(350);
            Close();
        }
        catch (Exception ex)
        {
            ReportError("管理器自更新失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task ImportDlssNrFileAsync()
    {
        using var dialog = new OpenFileDialog
        {
            Filter = "NVIDIA DLSS-NR (nvngx_dlssnr.dll)|nvngx_dlssnr.dll|DLL 文件 (*.dll)|*.dll",
            Title = "导入 nvngx_dlssnr.dll",
            CheckFileExists = true,
            Multiselect = false,
            RestoreDirectory = true
        };
        if (dialog.ShowDialog(this) != DialogResult.OK)
            return;

        SetBusy(true);
        try
        {
            var entry = await LibraryService.ImportDlssNrAsync(_store, dialog.FileName, "手动导入");
            _dlssNrs = LibraryService.GetDlssNrs(_store);
            _settings.SelectedDlssNrId = entry.Id;
            SaveSettings();
            RefreshGameList();
            AppendLog($"已导入 nvngx_dlssnr.dll v{entry.FileVersion}（SHA256: {entry.Sha256[..8]}）");
            PostToast("success", $"已启用 nvngx_dlssnr.dll v{entry.FileVersion}");
        }
        catch (Exception ex)
        {
            ReportError("导入 nvngx_dlssnr.dll 失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task ScanSystemDlssNrAsync()
    {
        SetBusy(true);
        try
        {
            AppendLog("正在扫描本机 NVIDIA DriverStore 与 NGX 缓存中的 nvngx_dlssnr.dll...");
            _scannedDlssNrs = await LibraryService.ScanSystemDlssNrAsync(_store);
            PushState();
            AppendLog(_scannedDlssNrs.Count > 0
                ? $"扫描到 {_scannedDlssNrs.Count} 个不同的 nvngx_dlssnr.dll 文件。"
                : "本机驱动与 NGX 缓存中未找到 nvngx_dlssnr.dll。");
            PostToast(_scannedDlssNrs.Count > 0 ? "success" : "info",
                _scannedDlssNrs.Count > 0 ? $"发现 {_scannedDlssNrs.Count} 个 nvngx_dlssnr.dll" : "未扫描到 nvngx_dlssnr.dll");
        }
        catch (Exception ex)
        {
            ReportError("扫描 nvngx_dlssnr.dll 失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task ImportScannedDlssNrAsync(string? path, string? sourceKind)
    {
        if (string.IsNullOrWhiteSpace(path))
            return;

        SetBusy(true);
        try
        {
            var entry = await LibraryService.ImportDlssNrAsync(_store, path, sourceKind ?? "本机扫描");
            _dlssNrs = LibraryService.GetDlssNrs(_store);
            _settings.SelectedDlssNrId = entry.Id;
            _scannedDlssNrs = await LibraryService.ScanSystemDlssNrAsync(_store);
            SaveSettings();
            RefreshGameList();
            AppendLog($"已导入并激活 nvngx_dlssnr.dll v{entry.FileVersion}（来自 {entry.SourceLabel}）");
            PostToast("success", $"已导入 nvngx_dlssnr.dll v{entry.FileVersion}");
        }
        catch (Exception ex)
        {
            ReportError("导入扫描到的 DLL 失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void SelectDlssNr(string? dlssNrId)
    {
        _settings.SelectedDlssNrId = string.IsNullOrWhiteSpace(dlssNrId) ? null : dlssNrId;
        SaveSettings();
        PushState();
        var active = ActiveDlssNr();
        AppendLog(active is null
            ? "已切换 DLSS-NR 部署策略：安装 Core 时不覆盖游戏目录中的 nvngx_dlssnr.dll。"
            : $"已选择默认部署的 nvngx_dlssnr.dll：v{active.FileVersion}");
    }

    private void DeleteDlssNr(string? dlssNrId)
    {
        if (string.IsNullOrWhiteSpace(dlssNrId))
            return;

        LibraryService.DeleteDlssNr(_store, dlssNrId);
        _dlssNrs = LibraryService.GetDlssNrs(_store);
        if (string.Equals(_settings.SelectedDlssNrId, dlssNrId, StringComparison.OrdinalIgnoreCase))
        {
            _settings.SelectedDlssNrId = _dlssNrs.FirstOrDefault()?.Id;
            SaveSettings();
        }
        PushState();
        AppendLog($"已从运行库移除：{dlssNrId}");
        PostToast("success", "已删除指定的 nvngx_dlssnr.dll 版本");
    }

    private async Task DeployDlssNrOnlyAsync(string? gameId)
    {
        var profile = FindProfile(gameId);
        var activeNr = ActiveDlssNr();
        if (profile is null || activeNr is null)
        {
            PostToast("info", activeNr is null ? "请先选择或导入一个 nvngx_dlssnr.dll 版本。" : "请先选择游戏。");
            return;
        }

        SetBusy(true);
        try
        {
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            var result = await InstallerService.DeployDlssNrOnlyAsync(activeNr, profile, _store, progress);
            profile.LastBackupPath = result.BackupPath;
            profile.LastUpdatedUtc = DateTimeOffset.UtcNow;
            profile.DeployedFiles = result.DeployedFiles;
            SaveSettings();
            RefreshGameList(profile.Id);
            PostToast("success", $"已为 {profile.Name} 部署 nvngx_dlssnr.dll v{activeNr.FileVersion}");
        }
        catch (Exception ex)
        {
            ReportError("部署 nvngx_dlssnr.dll 失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    // ------------------------------------------------------------ 外部运行库

    private void StartRuntimeDetection()
    {
        if (_busy || SelectedProfile() is not { } profile || !Directory.Exists(profile.InstallDirectory))
            return;
        _runtimeDetection?.Cancel();
        _runtimeDetection = new CancellationTokenSource();
        _runtimeDetectionTask = DetectRuntimesAsync(profile, _runtimeDetectionTask, _runtimeDetection.Token);
    }

    private async Task DetectRuntimesAsync(GameProfile profile, Task previous, CancellationToken cancellationToken)
    {
        await previous;
        try
        {
            var installs = await Task.Run(
                () => _runtimes.DetectAsync(profile.InstallDirectory, cancellationToken), cancellationToken);
            cancellationToken.ThrowIfCancellationRequested();
            _runtimeInstalls = installs;
            _runtimeInstallsGameId = profile.Id;
            PushState();
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex)
        {
            AppendLog($"{profile.Name}：运行库版本检测失败：{ex.Message}");
        }
    }

    private Task StopRuntimeDetectionAsync()
    {
        _runtimeDetection?.Cancel();
        return _runtimeDetectionTask;
    }

    /// <summary>运行库操作的公共外壳：占用忙碌状态、支持取消、统一报告错误。</summary>
    private async Task RunRuntimeOperationAsync(string failureTitle, Func<CancellationToken, Task> operation)
    {
        using var cancellation = new CancellationTokenSource();
        _runtimeOperation = cancellation;
        SetBusy(true);
        try
        {
            await operation(cancellation.Token);
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested)
        {
            AppendLog("已取消运行库操作，未完成的文件已丢弃。");
            PostToast("info", "已取消。");
        }
        catch (Exception ex)
        {
            ReportError(failureTitle, ex);
        }
        finally
        {
            _runtimeOperation = null;
            PostRuntimeProgress(null);
            SetBusy(false);
        }
    }

    private void QueueRuntimeDownloads(JsonElement root)
    {
        if (!root.TryGetProperty("items", out var items) || items.ValueKind != JsonValueKind.Array)
            return;

        var requested = items.EnumerateArray()
            .Select(x => _runtimes.Find(ReadString(x, "group"), ReadString(x, "version")))
            .ToList();
        if (!_runtimeDownloads.IsActive)
            _runtimeDownloadsDone = _runtimeDownloadsFailed = 0;
        foreach (var item in requested.Where(x => _runtimes.GetCacheState(x) != RuntimeCacheState.Ready))
        {
            if (_runtimeDownloads.Enqueue(item))
                AppendLog($"已加入下载：{item.Name} {item.Version}（{item.DownloadBytes / 1048576.0:F1} MB）");
        }
    }

    private void CancelRuntime(JsonElement root)
    {
        if (ReadBool(root, "all", false))
            _runtimeDownloads.CancelAll();
        else if (ReadString(root, "group") is { } group)
            _runtimeDownloads.Cancel(_runtimes.Find(group, ReadString(root, "version")));
        else
            _runtimeOperation?.Cancel();
    }

    private void OnRuntimeDownloadFinished(RuntimeItem item, Exception? failure)
    {
        if (IsDisposed || Disposing)
            return;

        var name = $"{item.Name} {item.Version}";
        if (failure is OperationCanceledException)
        {
            AppendLog($"已取消下载：{name}，未完成的文件已丢弃。");
        }
        else if (failure is not null)
        {
            _runtimeDownloadsFailed++;
            ReportError($"下载 {name} 失败", failure);
        }
        else
        {
            _runtimeDownloadsDone++;
            AppendLog($"已下载并校验完成：{name}");
        }

        PushState();
        if (_runtimeDownloads.IsActive || _runtimeDownloadsDone == 0)
            return;
        PostToast(
            _runtimeDownloadsFailed == 0 ? "success" : "warning",
            _runtimeDownloadsDone + _runtimeDownloadsFailed == 1
                ? $"{name} 已就绪"
                : _runtimeDownloadsFailed == 0
                    ? $"{_runtimeDownloadsDone} 个运行库已全部下载完成"
                    : $"下载结束：{_runtimeDownloadsDone} 个完成，{_runtimeDownloadsFailed} 个失败，失败的可以重新下载");
    }

    private void PostRuntimeDownloads() =>
        PostMessage(new { type = "runtimeDownloads", downloads = _runtimeDownloads.Snapshot() });

    /// <summary>正在下载的版本不能同时导入、校验或删除缓存。</summary>
    private bool IsRuntimeDownloading(RuntimeItem item)
    {
        if (!_runtimeDownloads.Contains(item))
            return false;
        PostToast("info", $"{item.Name} {item.Version} 正在下载，请等待完成或先取消。");
        return true;
    }

    private Task ImportRuntimeAsync(string? group, string? version)
    {
        var item = _runtimes.Find(group, version);
        if (IsRuntimeDownloading(item))
            return Task.CompletedTask;
        using var dialog = new OpenFileDialog
        {
            Filter = "运行库文件 (*.dll;*.zip)|*.dll;*.zip|所有文件 (*.*)|*.*",
            Title = $"导入 {item.Name} {item.Version}：{string.Join("、", item.Sources.Select(x => x.FileName))}",
            CheckFileExists = true,
            Multiselect = item.Sources.Count > 1,
            RestoreDirectory = true
        };
        if (dialog.ShowDialog(this) != DialogResult.OK)
            return Task.CompletedTask;

        var paths = dialog.FileNames;
        return RunRuntimeOperationAsync("导入运行库失败", async token =>
        {
            var progress = new Progress<RuntimeProgress>(PostRuntimeProgress);
            await Task.Run(() => _runtimes.ImportAsync(item, paths, progress, token), token);
            AppendLog($"已导入并校验完成：{item.Name} {item.Version}");
            PostToast("success", $"{item.Name} {item.Version} 已就绪");
        });
    }

    private Task VerifyRuntimeAsync(string? group, string? version)
    {
        var item = _runtimes.Find(group, version);
        if (IsRuntimeDownloading(item))
            return Task.CompletedTask;
        return RunRuntimeOperationAsync("校验运行库失败", async token =>
        {
            var valid = await Task.Run(() => _runtimes.VerifyAsync(item, token), token);
            AppendLog(valid
                ? $"校验完成：{item.Name} {item.Version} 与清单一致。"
                : $"校验失败：{item.Name} {item.Version} 的缓存已损坏，请重新下载或导入。");
            PostToast(valid ? "success" : "error", valid ? "缓存文件与清单一致" : "缓存已损坏，请重新下载或导入");
        });
    }

    private void DeleteRuntime(string? group, string? version)
    {
        var item = _runtimes.Find(group, version);
        if (IsRuntimeDownloading(item))
            return;
        _runtimes.DeleteCache(item);
        AppendLog($"已删除缓存：{item.Name} {item.Version}（游戏目录中的文件不受影响）");
        PostToast("success", "已删除缓存");
    }

    private Task PlanRuntimeAsync(string? gameId, string? group, string? version)
    {
        var item = _runtimes.Find(group, version);
        if (FindProfile(gameId) is not { } profile)
        {
            PostToast("info", "请先从左侧选择一个游戏。");
            return Task.CompletedTask;
        }

        return RunRuntimeOperationAsync("生成部署预览失败", async token =>
        {
            var plan = await Task.Run(() => _runtimes.BuildPlanAsync(item, profile, token), token);
            if (plan.BlockReason is not null)
            {
                AppendLog($"{profile.Name}：无法部署 {item.Name} {item.Version}：{plan.BlockReason}");
                PostToast("warning", plan.BlockReason);
                return;
            }

            PostMessage(new
            {
                type = "runtimePlan",
                plan = new
                {
                    gameId = profile.Id,
                    gameName = profile.Name,
                    group = item.Group,
                    version = item.Version,
                    name = item.Name,
                    write = plan.Files.Keys.Order().Select(x => new
                    {
                        path = x,
                        overwrites = File.Exists(Path.Combine(profile.InstallDirectory, x))
                    }).ToArray(),
                    remove = plan.Remove,
                    keep = plan.Keep,
                    warnings = plan.Warnings
                }
            });
        });
    }

    private Task DeployRuntimeAsync(string? gameId, string? group, string? version)
    {
        var item = _runtimes.Find(group, version);
        if (FindProfile(gameId) is not { } profile)
            return Task.CompletedTask;

        return RunRuntimeOperationAsync("部署运行库失败", async token =>
        {
            // 预览后目录可能已变化，部署前重新生成计划
            var plan = await Task.Run(() => _runtimes.BuildPlanAsync(item, profile, token), token);
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            var result = await InstallerService.DeployRuntimeAsync(plan, profile, _store, progress, token);
            profile.LastBackupPath = result.BackupPath;
            profile.LastUpdatedUtc = DateTimeOffset.UtcNow;
            profile.DeployedFiles = result.DeployedFiles;
            SaveSettings();
            RefreshGameList(profile.Id);
            AppendLog($"{profile.Name}：已部署 {item.Name} {item.Version}（{result.FilesCopied} 个文件）。");
            PostToast("success", $"已为 {profile.Name} 部署 {item.Name} {item.Version}");
        });
    }

    private void PostRuntimeProgress(RuntimeProgress? progress)
    {
        // Progress<T> 的回调可能晚于操作结束才到达，此时不再显示
        if (progress is not null && _runtimeOperation is null)
            return;
        PostMessage(new { type = "runtimeProgress", progress });
    }

    private object[] BuildRuntimeView(GameProfile? profile)
    {
        var detected = profile is not null && profile.Id == _runtimeInstallsGameId;
        return _runtimes.Catalog.GroupBy(x => x.Group).Select(group => (object)new
        {
            group = group.Key,
            name = group.First().Name,
            standalone = group.First().IsStandalone,
            installed = detected && _runtimeInstalls.TryGetValue(group.Key, out var install) ? install : null,
            versions = group.Select(item => new
            {
                version = item.Version,
                sizeMb = Math.Round(item.DownloadBytes / 1048576.0, 1),
                cache = _runtimes.GetCacheState(item).ToString().ToLowerInvariant(),
                files = item.Files.Count(),
                sources = item.Sources.Select(x => new { url = x.Url, sha256 = x.Sha256 }).ToArray()
            }).ToArray()
        }).ToArray();
    }

    private DlssNrEntry? ActiveDlssNr()
    {
        if (string.IsNullOrWhiteSpace(_settings.SelectedDlssNrId))
            return null;
        return _dlssNrs.FirstOrDefault(x => string.Equals(x.Id, _settings.SelectedDlssNrId, StringComparison.OrdinalIgnoreCase));
    }

    private void AddGame()
    {
        using var dialog = new OpenFileDialog
        {
            Filter = "游戏可执行文件 (*.exe)|*.exe|所有文件 (*.*)|*.*",
            Title = "选择游戏主程序",
            CheckFileExists = true,
            Multiselect = false,
            RestoreDirectory = true
        };
        if (dialog.ShowDialog(this) != DialogResult.OK)
            return;

        var exePath = Path.GetFullPath(dialog.FileName);
        var candidates = FindGameCandidates(exePath);
        if (candidates.Count > 1)
        {
            var selected = SelectGameCandidate(candidates);
            if (selected is null)
                return;
            exePath = selected.Path;
            AppendLog($"已根据主程序候选定位游戏：{selected.Path}");
        }
        else if (candidates.Count == 1 && !string.Equals(candidates[0].Path, exePath, StringComparison.OrdinalIgnoreCase))
        {
            exePath = candidates[0].Path;
            AppendLog($"已从启动器目录定位游戏主程序：{exePath}");
            MessageBox.Show(this, $"已定位到游戏实际主程序：\n{exePath}", "已修正游戏目录", MessageBoxButtons.OK,
                            MessageBoxIcon.Information);
        }
        else if (candidates.Count == 0 && LooksLikeLauncherDirectory(Path.GetDirectoryName(exePath)!))
        {
            var choice = MessageBox.Show(
                this,
                "所选文件所在目录像是启动器目录，但没有找到可确认的 UE Shipping、Unity 或 WinGDK 主程序。是否仍使用当前文件所在目录？",
                "无法确认游戏主程序",
                MessageBoxButtons.YesNo,
                MessageBoxIcon.Warning);
            if (choice != DialogResult.Yes)
                return;
        }

        exePath = Path.GetFullPath(exePath);
        var directory = Path.GetDirectoryName(exePath)!;
        var existing = _settings.Games.FirstOrDefault(x =>
            !string.IsNullOrWhiteSpace(x.GameExePath) &&
            string.Equals(Path.GetFullPath(x.GameExePath), exePath, StringComparison.OrdinalIgnoreCase));
        if (existing is not null)
        {
            _selectedGameId = existing.Id;
            AppendLog($"游戏已经在列表中：{existing.Name}");
            PostToast("info", $"已选中 {existing.Name}");
            return;
        }

        var versionInfo = FileVersionInfo.GetVersionInfo(exePath);
        var name = versionInfo.ProductName?.Trim();
        if (string.IsNullOrWhiteSpace(name))
            name = Path.GetFileNameWithoutExtension(exePath);

        var profile = new GameProfile
        {
            Name = name,
            GameExePath = exePath,
            InstallDirectory = directory,
            ProxyName = "dxgi.dll"
        };
        _settings.Games.Add(profile);
        _selectedGameId = profile.Id;
        SaveSettings();
        RefreshGameList(profile.Id);
        AppendLog($"已添加游戏：{profile.Name}");
        PostToast("success", $"已添加 {profile.Name}");
    }

    private static bool LooksLikeLauncherDirectory(string directory)
    {
        return Directory.Exists(Path.Combine(directory, "Engine")) ||
               Directory.Exists(Path.Combine(directory, "Binaries"));
    }

    private static IReadOnlyList<GameExecutableCandidate> FindGameCandidates(string selectedExePath)
    {
        var selectedDirectory = Path.GetDirectoryName(selectedExePath)!;
        var candidates = new Dictionary<string, GameExecutableCandidate>(StringComparer.OrdinalIgnoreCase);

        void Add(string path, string kind)
        {
            if (File.Exists(path))
                candidates[Path.GetFullPath(path)] = new GameExecutableCandidate(Path.GetFullPath(path), kind);
        }

        var selectedName = Path.GetFileNameWithoutExtension(selectedExePath);
        if (selectedName.EndsWith("-Win64-Shipping", StringComparison.OrdinalIgnoreCase) ||
            selectedDirectory.EndsWith("WinGDK", StringComparison.OrdinalIgnoreCase) ||
            File.Exists(Path.Combine(selectedDirectory, "UnityPlayer.dll")))
        {
            Add(selectedExePath, File.Exists(Path.Combine(selectedDirectory, "UnityPlayer.dll")) ? "Unity" : "游戏主程序");
        }

        if (!LooksLikeLauncherDirectory(selectedDirectory))
            return candidates.Values.ToArray();

        try
        {
            var win64 = Path.Combine(selectedDirectory, "Binaries", "Win64");
            if (Directory.Exists(win64))
            {
                foreach (var path in Directory.EnumerateFiles(win64, "*-Win64-Shipping.exe", SearchOption.TopDirectoryOnly))
                    Add(path, "UE Win64 Shipping");
            }

            var winGdk = Path.Combine(selectedDirectory, "Binaries", "WinGDK");
            if (Directory.Exists(winGdk))
            {
                foreach (var path in Directory.EnumerateFiles(winGdk, "*.exe", SearchOption.TopDirectoryOnly))
                    Add(path, "WinGDK/Xbox");
            }

            foreach (var unityMarker in Directory.EnumerateFiles(selectedDirectory, "UnityPlayer.dll", SearchOption.AllDirectories))
            {
                var unityDirectory = Path.GetDirectoryName(unityMarker)!;
                foreach (var path in Directory.EnumerateFiles(unityDirectory, "*.exe", SearchOption.TopDirectoryOnly))
                    Add(path, "Unity");
            }
        }
        catch (UnauthorizedAccessException)
        {
        }
        catch (DirectoryNotFoundException)
        {
        }

        return candidates.Values.OrderBy(x => x.Path, StringComparer.OrdinalIgnoreCase).ToArray();
    }

    private GameExecutableCandidate? SelectGameCandidate(IReadOnlyList<GameExecutableCandidate> candidates)
    {
        using var dialog = new Form
        {
            Text = "选择游戏实际主程序",
            StartPosition = FormStartPosition.CenterParent,
            ClientSize = new Size(720, 420),
            MinimizeBox = false,
            MaximizeBox = false,
            ShowInTaskbar = false
        };
        var list = new ListBox { Dock = DockStyle.Fill, DisplayMember = nameof(GameExecutableCandidate.DisplayName) };
        foreach (var candidate in candidates)
            list.Items.Add(candidate);
        list.SelectedIndex = 0;

        var choose = new Button { Text = "使用此主程序", DialogResult = DialogResult.OK, AutoSize = true };
        var cancel = new Button { Text = "取消", DialogResult = DialogResult.Cancel, AutoSize = true };
        var buttons = new FlowLayoutPanel
        {
            Dock = DockStyle.Bottom,
            Height = 48,
            FlowDirection = FlowDirection.RightToLeft,
            Padding = new Padding(8)
        };
        buttons.Controls.Add(cancel);
        buttons.Controls.Add(choose);
        dialog.Controls.Add(list);
        dialog.Controls.Add(buttons);
        dialog.AcceptButton = choose;
        dialog.CancelButton = cancel;

        return dialog.ShowDialog(this) == DialogResult.OK && list.SelectedItem is GameExecutableCandidate selected
            ? selected
            : null;
    }

    private void RemoveGame(string? gameId)
    {
        var profile = FindProfile(gameId);
        if (profile is null)
            return;

        _settings.Games.Remove(profile);
        if (string.Equals(_selectedGameId, profile.Id, StringComparison.OrdinalIgnoreCase))
            _selectedGameId = null;
        SaveSettings();
        RefreshGameList();
        AppendLog($"已移除记录：{profile.Name}");
        PostToast("success", "已移除游戏记录");
    }

    private static NetworkConfig ReadNetworkConfig(JsonElement root) => NetworkConfig.Create(
        ReadString(root, "proxyMode"), ReadString(root, "proxyUrl"), ReadString(root, "mirror"));

    private void SaveNetwork(NetworkConfig config)
    {
        _settings.ProxyMode = config.ProxyMode;
        _settings.ProxyUrl = config.ProxyUrl;
        _settings.GitHubMirror = config.Mirror;
        NetworkService.Current = config;
        if (!SaveSettings())
            return;

        PushState();
        PostMessage(new { type = "networkSaved" });
        PostToast("success", "网络设置已保存。");
    }

    private async Task TestNetworkAsync(JsonElement root)
    {
        IReadOnlyList<NetworkCheck> results = [];
        try
        {
            var config = ReadNetworkConfig(root);
            // 取最小的 Release 文件，与管理器和 Core 的更新走同一条下载路径
            var sample = _runtimes.Catalog.SelectMany(x => x.Sources)
                .Where(x => x.Url.StartsWith("https://github.com/", StringComparison.Ordinal))
                .MinBy(x => x.Bytes)!;
            var api = PackageService.NormalizeReleasesQueryUri(new Uri(_settings.GitHubApiUrl)).AbsoluteUri;
            results = await NetworkService.TestAsync(config, api, sample.Url, sample.Bytes);
        }
        finally
        {
            PostMessage(new { type = "networkTest", results });
        }
    }

    private void SetProxy(string? gameId, string? proxyName)
    {
        var profile = FindProfile(gameId);
        if (profile is null || string.IsNullOrWhiteSpace(proxyName))
            return;

        var normalized = InstallerService.NormalizeProxyName(proxyName);
        profile.ProxyName = normalized;
        SaveSettings();
        RefreshGameList(profile.Id);
        AppendLog($"{profile.Name} 的代理文件已设置为 {normalized}");
        PostToast("success", $"代理 DLL 已设置为 {normalized}");
    }

    private void OpenFolder(string? gameId)
    {
        var profile = FindProfile(gameId);
        if (profile is null || !Directory.Exists(profile.InstallDirectory))
            return;

        Process.Start(new ProcessStartInfo
        {
            FileName = profile.InstallDirectory,
            UseShellExecute = true
        });
    }

    private async Task CollectDiagnosticsAsync(string? gameId, int eventHours, bool includeDumps, bool configureLocalDumps)
    {
        var profile = FindProfile(gameId);
        if (profile is null)
        {
            PostToast("info", "请先从左侧选择一个游戏。");
            return;
        }

        SetBusy(true);
        try
        {
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            var result = await DiagnosticsService.CollectAsync(
                profile,
                _store,
                new DiagnosticsOptions
                {
                    EventHours = eventHours,
                    IncludeDumps = includeDumps,
                    ConfigureLocalDumps = configureLocalDumps
                },
                progress);

            _lastDiagnosticsPath = result.ZipPath ?? result.Folder;
            _lastDiagnosticsGame = profile.Name;
            AppendLog($"{profile.Name}：诊断包已生成：{_lastDiagnosticsPath}");
            if (configureLocalDumps)
                AppendLog($"{profile.Name}：已开启崩溃转储记录，复现崩溃后请再收集一次。");
            PostToast("success", "诊断包已生成，已在资源管理器中选中。");
            RevealDiagnostics();
        }
        catch (Exception ex)
        {
            ReportError("收集诊断信息失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void RevealDiagnostics()
    {
        if (!string.IsNullOrWhiteSpace(_lastDiagnosticsPath) && Path.Exists(_lastDiagnosticsPath))
        {
            Process.Start(new ProcessStartInfo
            {
                FileName = "explorer.exe",
                Arguments = $"/select,\"{_lastDiagnosticsPath}\"",
                UseShellExecute = false
            });
            return;
        }

        var directory = DiagnosticsService.DiagnosticsDirectory(_store);
        Directory.CreateDirectory(directory);
        Process.Start(new ProcessStartInfo { FileName = directory, UseShellExecute = true });
    }

    private async Task InstallCurrentAsync(string? gameId)
    {
        var profile = FindProfile(gameId);
        if (profile is null)
        {
            PostToast("info", "请先从左侧添加并选择一个游戏。");
            return;
        }
        await InstallProfileAsync(profile);
    }

    private async Task InstallAllAsync()
    {
        if (_package is null)
        {
            PostToast("info", "请先选择或下载一个 OptiScaler Core 包。");
            return;
        }

        var profiles = _settings.Games.Where(x => Directory.Exists(x.InstallDirectory)).ToList();
        if (profiles.Count == 0)
        {
            PostToast("info", "列表中没有有效的游戏目录，请先添加游戏。");
            return;
        }

        SetBusy(true);
        var success = 0;
        var failed = 0;
        try
        {
            foreach (var profile in profiles)
            {
                try
                {
                    await InstallProfileCoreAsync(profile);
                    success++;
                }
                catch (Exception ex)
                {
                    failed++;
                    AppendLog($"更新失败：{profile.Name}：{ex.Message}");
                }
            }
            SaveSettings();
            RefreshGameList();
            PostToast(failed == 0 ? "success" : "warning", $"批量更新完成：成功 {success} 个，失败 {failed} 个。");
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task InstallProfileAsync(GameProfile profile)
    {
        if (_package is null)
        {
            PostToast("info", "请先选择或下载一个 OptiScaler Core 包。");
            return;
        }

        SetBusy(true);
        try
        {
            await InstallProfileCoreAsync(profile);
            RefreshGameList(profile.Id);
            PostToast("success", $"已完成 {profile.Name} 的安装 / 更新。");
        }
        catch (Exception ex)
        {
            ReportError("安装或更新失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task InstallProfileCoreAsync(GameProfile profile)
    {
        if (_package is null)
            throw new InvalidOperationException("没有载入 Core 更新包。");

        var activeNr = ActiveDlssNr();
        var previousInstalledVersion = profile.InstalledVersion;
        var previousManagedProxyName = profile.ManagedProxyName;
        var previousBackupPath = profile.LastBackupPath;
        var previousUpdatedUtc = profile.LastUpdatedUtc;
        var previousDeployedFiles = new Dictionary<string, string>(profile.DeployedFiles, StringComparer.OrdinalIgnoreCase);

        var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
        var result = await InstallerService.InstallAsync(
            _package,
            profile,
            _store,
            activeNr,
            progress,
            conflict => ShowProxyConflict(conflict, profile));

        profile.InstalledVersion = _package.Version;
        profile.ManagedProxyName = result.InstalledProxyName;
        profile.LastBackupPath = result.BackupPath;
        profile.LastUpdatedUtc = DateTimeOffset.UtcNow;
        profile.DeployedFiles = result.DeployedFiles;
        if (!SaveSettings())
        {
            profile.InstalledVersion = previousInstalledVersion;
            profile.ManagedProxyName = previousManagedProxyName;
            profile.LastBackupPath = previousBackupPath;
            profile.LastUpdatedUtc = previousUpdatedUtc;
            profile.DeployedFiles = previousDeployedFiles;
            throw new InvalidOperationException($"安装文件已复制，但 settings.json 保存失败。备份仍保留在 {result.BackupPath}。");
        }
        AppendLog($"{profile.Name}：安装完成（{result.FilesCopied} 个文件，Hash 复用 {result.DeduplicatedHits} 个）。");
    }

    private async Task RestoreAsync(string? gameId)
    {
        var profile = FindProfile(gameId);
        if (profile is null)
            return;
        if (string.IsNullOrWhiteSpace(profile.LastBackupPath))
        {
            PostToast("info", "这个游戏没有由管理器创建的备份。");
            return;
        }

        SetBusy(true);
        try
        {
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            await InstallerService.RestoreAsync(profile, _store, progress);
            profile.InstalledVersion = InstallerService.DetectInstalledVersion(profile);
            profile.ManagedProxyName = InstallerService.DetectManagedProxyName(profile);
            profile.LastBackupPath = null;
            SaveSettings();
            RefreshGameList(profile.Id);
            PostToast("success", $"已恢复 {profile.Name} 的最近一次备份。");
        }
        catch (Exception ex)
        {
            ReportError("恢复失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task UninstallAsync(string? gameId)
    {
        var profile = FindProfile(gameId);
        if (profile is null)
            return;
        if (string.IsNullOrWhiteSpace(profile.LastBackupPath) &&
            string.IsNullOrWhiteSpace(profile.ManagedProxyName) &&
            string.IsNullOrWhiteSpace(profile.InstalledVersion) &&
            profile.DeployedFiles.Count == 0)
        {
            PostToast("info", "这个游戏没有由管理器安装的文件。");
            return;
        }

        SetBusy(true);
        try
        {
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            await InstallerService.UninstallAsync(profile, _store, progress);
            profile.InstalledVersion = null;
            profile.ManagedProxyName = null;
            profile.LastBackupPath = null;
            profile.DeployedFiles.Clear();
            SaveSettings();
            RefreshGameList(profile.Id);
            PostToast("success", $"已卸载 {profile.Name} 的 OptiScaler。");
        }
        catch (Exception ex)
        {
            ReportError("卸载失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task PruneBackupsAsync(string? gameId)
    {
        var profile = FindProfile(gameId);
        if (profile is null)
            return;

        SetBusy(true);
        try
        {
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            var (removedSnapshots, removedBlobs, freedBytes) =
                await InstallerService.PruneBackupsAsync(profile, _store, _settings.Games, progress);
            RefreshGameList(profile.Id);
            PostToast("success", $"已整理备份：清理 {removedSnapshots} 个中间快照，释放 {freedBytes / 1048576.0:F2} MB。");
        }
        catch (Exception ex)
        {
            ReportError("整理备份失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private GameProfile? FindProfile(string? gameId)
    {
        if (string.IsNullOrWhiteSpace(gameId))
            return null;
        return _settings.Games.FirstOrDefault(x => string.Equals(x.Id, gameId, StringComparison.OrdinalIgnoreCase));
    }

    private GameProfile? SelectedProfile() => FindProfile(_selectedGameId);

    private void RefreshGameList(string? keepSelectedId = null)
    {
        var selectedId = keepSelectedId ?? _selectedGameId;
        var settingsChanged = false;
        foreach (var profile in _settings.Games)
        {
            var managedProxyName = InstallerService.DetectManagedProxyName(profile);
            if (!string.Equals(profile.ManagedProxyName, managedProxyName, StringComparison.OrdinalIgnoreCase))
            {
                profile.ManagedProxyName = managedProxyName;
                settingsChanged = true;
            }
            profile.InstalledVersion = InstallerService.DetectInstalledVersion(profile);
            var (nrVersion, nrSha) = InstallerService.DetectInstalledDlssNr(profile);
            profile.InstalledDlssNrVersion = nrVersion;
            profile.InstalledDlssNrSha256 = nrSha;
            profile.BackupStats = InstallerService.GetBackupStats(profile, _store);
        }

        if (settingsChanged)
            SaveSettings();

        if (selectedId is null || _settings.Games.All(x => !string.Equals(x.Id, selectedId, StringComparison.OrdinalIgnoreCase)))
            selectedId = _settings.Games.FirstOrDefault()?.Id;
        _selectedGameId = selectedId;
        PushState();
    }

    private object BuildState()
    {
        var profile = SelectedProfile();
        var activeNr = ActiveDlssNr();
        var hasPackage = _package is not null;
        var hasGame = profile is not null;
        var hasValidGame = _settings.Games.Any(x => Directory.Exists(x.InstallDirectory));
        var canInstallCurrent = hasPackage && hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy;
        var canInstallAll = hasPackage && hasValidGame && !_busy;
        var canUninstall = hasGame &&
            (!string.IsNullOrWhiteSpace(profile?.LastBackupPath) ||
             !string.IsNullOrWhiteSpace(profile?.ManagedProxyName) ||
             !string.IsNullOrWhiteSpace(profile?.InstalledVersion) ||
             profile?.DeployedFiles.Count > 0) &&
            !_busy;
        var guidance = _busy
            ? "正在处理，请不要关闭管理器或启动相关游戏。"
            : !hasPackage
                ? "下一步：先载入或下载一个 OptiScaler Core 包。"
                : !hasGame
                    ? "下一步：从左侧添加并选择一个游戏。"
                    : !Directory.Exists(profile!.InstallDirectory)
                        ? "当前游戏目录不存在，请重新添加正确的游戏 EXE。"
                        : "可以安装当前游戏，也可以批量更新左侧所有有效游戏。";

        return new
        {
            managerVersion = ManagerVersionInfo.Current,
            busy = _busy,
            maximized = WindowState == FormWindowState.Maximized,
            localWorkspaceCoreRoot = _localWorkspaceCoreRoot,
            games = _settings.Games.Select(BuildGameView).ToArray(),
            selectedGameId = _selectedGameId,
            selectedGame = profile is null ? null : BuildGameView(profile),
            package = _package is null
                ? null
                : new
                {
                    id = _package.Id,
                    version = _package.Version,
                    sha256Short = _package.OptiScalerSha256.Length >= 8 ? _package.OptiScalerSha256[..8] : "",
                    displayName = _package.DisplayName,
                    source = _package.Source,
                    includesOptiScalerIni = _package.IncludesOptiScalerIni,
                    includesD3D12Core = _package.IncludesD3D12Core
                },
            cores = _cores.Select(c => new
            {
                id = c.Id,
                version = c.Version,
                sha256Short = c.OptiScalerSha256.Length >= 8 ? c.OptiScalerSha256[..8] : "",
                sourceLabel = c.SourceLabel,
                importedAt = c.ImportedAtUtc,
                sizeMb = Math.Round(c.TotalSizeBytes / 1048576.0, 2),
                includesOptiScalerIni = c.IncludesOptiScalerIni,
                includesD3D12Core = c.IncludesD3D12Core
            }).ToArray(),
            selectedCoreId = _settings.SelectedCoreId,
            dlssNrs = _dlssNrs.Select(n => new
            {
                id = n.Id,
                fileVersion = n.FileVersion,
                productVersion = n.ProductVersion,
                sha256Short = n.Sha256.Length >= 8 ? n.Sha256[..8] : "",
                sourceLabel = n.SourceLabel,
                sizeMb = Math.Round(n.FileSize / 1048576.0, 2),
                importedAt = n.ImportedAtUtc
            }).ToArray(),
            selectedDlssNrId = _settings.SelectedDlssNrId,
            activeDlssNr = activeNr is null
                ? null
                : new
                {
                    id = activeNr.Id,
                    fileVersion = activeNr.FileVersion,
                    sha256Short = activeNr.Sha256.Length >= 8 ? activeNr.Sha256[..8] : "",
                    sourceLabel = activeNr.SourceLabel
                },
            scannedDlssNrs = _scannedDlssNrs.Select(s => new
            {
                path = s.Path,
                fileVersion = s.FileVersion,
                sha256Short = s.Sha256.Length >= 8 ? s.Sha256[..8] : "",
                sizeMb = Math.Round(s.FileSize / 1048576.0, 2),
                sourceKind = s.SourceKind,
                alreadyImported = s.AlreadyImported,
                lastWriteTime = s.LastWriteTimeUtc
            }).ToArray(),
            latestRelease = _latestRelease is null
                ? null
                : new
                {
                    tagName = _latestRelease.TagName,
                    releaseName = _latestRelease.ReleaseName,
                    releaseNotes = _latestRelease.ReleaseNotes,
                    publishedAt = _latestRelease.PublishedAt,
                    coreAssetName = _latestRelease.CoreAssetName,
                    remoteCoreVersion = _latestRelease.RemoteCoreVersion,
                    hasCoreDownload = !string.IsNullOrWhiteSpace(_latestRelease.CoreDownloadUrl),
                    managerAssetName = _latestRelease.ManagerAssetName,
                    remoteManagerVersion = _latestRelease.RemoteManagerVersion,
                    hasManagerDownload = !string.IsNullOrWhiteSpace(_latestRelease.ManagerDownloadUrl),
                    hasManagerUpdate = _latestRelease.HasManagerUpdate
                },
            guidance,
            diagnostics = new
            {
                lastPath = _lastDiagnosticsPath,
                lastGame = _lastDiagnosticsGame
            },
            network = new
            {
                proxyMode = _settings.ProxyMode,
                proxyUrl = _settings.ProxyUrl,
                mirror = _settings.GitHubMirror,
                mirrorPresets = NetworkService.MirrorPresets
            },
            runtimes = BuildRuntimeView(profile),
            logs = _logs.ToArray(),
            can = new
            {
                deployRuntime = hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy,
                installCurrent = canInstallCurrent,
                installAll = canInstallAll,
                deployDlssNr = hasGame && activeNr is not null && Directory.Exists(profile?.InstallDirectory) && !_busy,
                restore = hasGame && !string.IsNullOrWhiteSpace(profile?.LastBackupPath) && !_busy,
                pruneBackups = hasGame && (profile?.BackupStats?.SnapshotCount ?? 0) > 2 && !_busy,
                proxy = hasGame && !_busy,
                openFolder = hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy,
                uninstall = canUninstall,
                diagnose = hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy,
                remove = hasGame && !_busy
            }
        };
    }

    private static object BuildGameView(GameProfile profile)
    {
        var stats = profile.BackupStats ?? new BackupStats();
        return new
        {
            id = profile.Id,
            name = profile.Name,
            path = profile.DisplayPath,
            exists = Directory.Exists(profile.InstallDirectory),
            installedVersion = profile.InstalledVersion,
            installedDlssNrVersion = profile.InstalledDlssNrVersion,
            installedDlssNrShaShort = profile.InstalledDlssNrSha256 is { Length: >= 8 } s ? s[..8] : null,
            proxyName = profile.ProxyName,
            managedProxyName = profile.ManagedProxyName,
            hasBackup = !string.IsNullOrWhiteSpace(profile.LastBackupPath) || stats.SnapshotCount > 0,
            backupSnapshots = stats.SnapshotCount,
            backupUniqueBlobs = stats.UniqueBlobCount,
            backupPhysicalMb = Math.Round(stats.PhysicalBytes / 1048576.0, 2),
            backupLogicalMb = Math.Round(stats.LogicalBytes / 1048576.0, 2),
            lastUpdated = profile.LastUpdatedUtc
        };
    }

    private void SetBusy(bool busy)
    {
        _busy = busy;
        PushState();
    }

    private bool SaveSettings()
    {
        try
        {
            _store.Save(_settings);
            return true;
        }
        catch (Exception ex)
        {
            ReportError("保存管理器设置失败", ex);
            return false;
        }
    }

    private ProxyConflictAction ShowProxyConflict(ProxyConflict conflict, GameProfile profile)
    {
        using var dialog = new Form
        {
            Text = "检测到代理 DLL 冲突",
            StartPosition = FormStartPosition.CenterParent,
            ClientSize = new Size(720, 300),
            MinimizeBox = false,
            MaximizeBox = false,
            ShowInTaskbar = false
        };
        var text = new Label
        {
            Dock = DockStyle.Fill,
            Padding = new Padding(16),
            Text = $"目标文件已存在且不是 OptiScaler 代理：\n\n{conflict.Path}\n\n" +
                   $"OriginalFilename：{conflict.OriginalFilename}\nProductName：{conflict.ProductName}\n\n" +
                   "可以备份原文件后继续，先更换代理文件名，或取消安装。"
        };
        var backup = new Button { Text = "备份原代理并继续", AutoSize = true };
        var change = new Button { Text = "更换代理文件名", AutoSize = true };
        var cancel = new Button { Text = "取消安装", AutoSize = true, DialogResult = DialogResult.Cancel };
        var buttons = new FlowLayoutPanel
        {
            Dock = DockStyle.Bottom,
            Height = 52,
            FlowDirection = FlowDirection.RightToLeft,
            Padding = new Padding(8)
        };
        ProxyConflictAction result = ProxyConflictAction.Cancel;
        backup.Click += (_, _) => { result = ProxyConflictAction.BackupAndContinue; dialog.DialogResult = DialogResult.OK; };
        change.Click += (_, _) => { result = ProxyConflictAction.ChangeProxyName; dialog.DialogResult = DialogResult.OK; };
        buttons.Controls.Add(cancel);
        buttons.Controls.Add(change);
        buttons.Controls.Add(backup);
        dialog.Controls.Add(text);
        dialog.Controls.Add(buttons);
        dialog.CancelButton = cancel;
        dialog.ShowDialog(this);
        if (result == ProxyConflictAction.ChangeProxyName)
            AppendLog($"已取消本次安装，请先将 {profile.Name} 的代理 DLL 改为其他名称后重试。");
        return result;
    }

    private void ReportPackageWarnings(PackageInfo package)
    {
        foreach (var warning in package.Warnings)
            AppendLog($"包检查警告：{warning}");
        if (package.Warnings.Count > 0)
            PostToast("warning", $"包已载入，但有 {package.Warnings.Count} 项运行时清单警告。请查看操作日志。");
    }

    private void AppendLog(string message)
    {
        if (IsDisposed)
            return;
        _logs.Add($"[{DateTime.Now:HH:mm:ss}] {message}");
        if (_logs.Count > 300)
            _logs.RemoveRange(0, _logs.Count - 300);
        PushState();
    }

    private void ReportError(string title, Exception ex)
    {
        var message = NetworkService.IsNetworkError(ex)
            ? $"{NetworkService.Describe(ex)}。可点击右上角的齿轮设置代理或下载加速。"
            : ex.Message;
        AppendLog($"{title}：{message}");
        PostToast("error", $"{title}：{message}");
    }

    private bool CanPost => _webReady && !IsDisposed && _webView.CoreWebView2 is not null;

    private void PostMessage(object payload)
    {
        if (CanPost)
            _webView.CoreWebView2.PostWebMessageAsJson(JsonSerializer.Serialize(payload, _jsonOptions));
    }

    private void PushState()
    {
        if (CanPost)
            PostMessage(new { type = "state", state = BuildState() });
    }

    private void PostToast(string level, string message) => PostMessage(new { type = "toast", level, message });

    private static string? ReadString(JsonElement root, string propertyName)
    {
        return root.TryGetProperty(propertyName, out var element) && element.ValueKind == JsonValueKind.String
            ? element.GetString()
            : null;
    }

    private static int ReadInt(JsonElement root, string propertyName, int fallback)
    {
        return root.TryGetProperty(propertyName, out var element) &&
               element.ValueKind == JsonValueKind.Number && element.TryGetInt32(out var value)
            ? value
            : fallback;
    }

    private static bool ReadBool(JsonElement root, string propertyName, bool fallback)
    {
        if (!root.TryGetProperty(propertyName, out var element))
            return fallback;
        return element.ValueKind switch
        {
            JsonValueKind.True => true,
            JsonValueKind.False => false,
            _ => fallback
        };
    }

    private void HandleWindowControl(string? action)
    {
        switch (action)
        {
            case "minimize":
                WindowState = FormWindowState.Minimized;
                break;
            case "maximize":
                WindowState = WindowState == FormWindowState.Maximized
                    ? FormWindowState.Normal
                    : FormWindowState.Maximized;
                break;
            case "close":
                Close();
                break;
        }
    }

    private void BeginWindowDrag()
    {
        if (WindowState == FormWindowState.Maximized)
            return;

        ReleaseCapture();
        SendMessage(Handle, WmNcLButtonDown, (nint)HtCaption, 0);
    }

    protected override void WndProc(ref Message message)
    {
        // 阻止系统在窗口失去/重获焦点时绘制传统非客户区边框
        if (message.Msg == WmNcActivate)
        {
            message.Result = 1;
            return;
        }

        base.WndProc(ref message);
    }

    private void ApplyManualResize(ResizeDirection direction, Point startMouseScreen, Rectangle startBounds)
    {
        var current = Cursor.Position;
        var dx = current.X - startMouseScreen.X;
        var dy = current.Y - startMouseScreen.Y;

        var left = startBounds.Left;
        var top = startBounds.Top;
        var right = startBounds.Right;
        var bottom = startBounds.Bottom;

        if (direction is ResizeDirection.Left or ResizeDirection.TopLeft or ResizeDirection.BottomLeft)
            left = Math.Min(startBounds.Left + dx, right - MinimumSize.Width);
        if (direction is ResizeDirection.Right or ResizeDirection.TopRight or ResizeDirection.BottomRight)
            right = Math.Max(startBounds.Right + dx, left + MinimumSize.Width);
        if (direction is ResizeDirection.Top or ResizeDirection.TopLeft or ResizeDirection.TopRight)
            top = Math.Min(startBounds.Top + dy, bottom - MinimumSize.Height);
        if (direction is ResizeDirection.Bottom or ResizeDirection.BottomLeft or ResizeDirection.BottomRight)
            bottom = Math.Max(startBounds.Bottom + dy, top + MinimumSize.Height);

        var next = Rectangle.FromLTRB(left, top, right, bottom);
        if (next != Bounds)
            Bounds = next;
    }

    private enum ResizeDirection
    {
        Top,
        Bottom,
        Left,
        Right,
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight
    }

    private sealed class ResizeGrip : Control
    {
        private bool _dragging;
        private Point _startMouse;
        private Rectangle _startBounds;

        public ResizeGrip(ResizeDirection direction, Cursor cursor, Color edgeColor)
        {
            Direction = direction;
            Cursor = cursor;
            BackColor = edgeColor;
            TabStop = false;
            SetStyle(ControlStyles.Selectable, false);
        }

        public ResizeDirection Direction { get; }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button != MouseButtons.Left || Parent is not MainForm form || form.WindowState != FormWindowState.Normal)
                return;

            _dragging = true;
            _startMouse = Cursor.Position;
            _startBounds = form.Bounds;
            Capture = true;
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            if (!_dragging || Parent is not MainForm form)
                return;

            form.ApplyManualResize(Direction, _startMouse, _startBounds);
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (!_dragging)
                return;

            _dragging = false;
            Capture = false;
        }
    }
}
