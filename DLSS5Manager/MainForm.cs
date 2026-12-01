using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace DLSS5Manager;

public sealed class MainForm : Form
{
    private const int WmNcHitTest = 0x0084;
    private const int WmNcCalcSize = 0x0083;
    private const int WmNcLButtonDown = 0x00A1;
    private const int HtClient = 1;
    private const int HtCaption = 2;
    private const int HtLeft = 10;
    private const int HtRight = 11;
    private const int HtTop = 12;
    private const int HtTopLeft = 13;
    private const int HtTopRight = 14;
    private const int HtBottom = 15;
    private const int HtBottomLeft = 16;
    private const int HtBottomRight = 17;
    private const int ResizeBorder = 8;
    private const int WsThickFrame = 0x00040000;
    private const int DwmwaUseImmersiveDarkMode = 20;
    private const int DwmwaBorderColor = 34;
    private const int DwmwaCaptionColor = 35;
    private const int DwmwaColorNone = unchecked((int)0xFFFFFFFE);
    private const string WebHostName = "dlss5.local";

    [DllImport("user32.dll")]
    private static extern bool ReleaseCapture();

    [DllImport("user32.dll")]
    private static extern nint SendMessage(nint hWnd, int message, nint wParam, nint lParam);

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(nint hwnd, int attribute, ref int value, int valueSize);

    private static readonly string[] ProxyNames =
    [
        "dxgi.dll", "winmm.dll", "version.dll", "d3d12.dll", "dbghelp.dll",
        "wininet.dll", "winhttp.dll", "nvapi64.dll", "nvngx.dll"
    ];

    private readonly AppStore _store = new();
    private readonly ManagerSettings _settings;
    private readonly List<string> _logs = [];
    private readonly JsonSerializerOptions _jsonOptions = new(JsonSerializerDefaults.Web);
    private readonly WebView2 _webView = new();
    private readonly List<ResizeGrip> _resizeGrips = [];
    private PackageInfo? _package;
    private string? _selectedGameId;
    private bool _busy;
    private bool _webReady;
    private bool _startupLoaded;
    private FormWindowState _lastWindowState = FormWindowState.Normal;
    private string? _lastDiagnosticsPath;
    private string? _lastDiagnosticsGame;

    public MainForm()
    {
        _settings = _store.Load();
        BuildUi();
        FormClosed += (_, _) => SaveSettings();
        Shown += async (_, _) => await InitializeWebViewAsync();
    }

    private void BuildUi()
    {
        Text = "DLSS 5 Manager · OptiScaler 多游戏管理器";
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96F, 96F);
        MinimumSize = new Size(900, 640);
        ClientSize = new Size(1280, 840);
        BackColor = Color.FromArgb(11, 16, 32);
        FormBorderStyle = FormBorderStyle.None;
        try
        {
            // The taskbar and Alt+Tab use the form icon; reuse the one compiled into the executable.
            Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? Icon;
        }
        catch
        {
            // A missing icon must not stop the manager from starting.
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
            var borderColor = DwmwaColorNone;
            var captionColor = ToColorRef(Color.FromArgb(11, 16, 32));

            DwmSetWindowAttribute(Handle, DwmwaUseImmersiveDarkMode, ref darkMode, sizeof(int));
            DwmSetWindowAttribute(Handle, DwmwaBorderColor, ref borderColor, sizeof(int));
            DwmSetWindowAttribute(Handle, DwmwaCaptionColor, ref captionColor, sizeof(int));
        }
        catch (DllNotFoundException)
        {
            // DWM is present on supported Windows versions; keep the window usable on older systems.
        }
    }

    private static int ToColorRef(Color color)
    {
        return color.R | (color.G << 8) | (color.B << 16);
    }

    protected override CreateParams CreateParams
    {
        get
        {
            var parameters = base.CreateParams;
            parameters.Style |= WsThickFrame;
            return parameters;
        }
    }

    private void CreateResizeGrips()
    {
        AddResizeGrip(HtTop, Cursors.SizeNS);
        AddResizeGrip(HtBottom, Cursors.SizeNS);
        AddResizeGrip(HtLeft, Cursors.SizeWE);
        AddResizeGrip(HtRight, Cursors.SizeWE);
        AddResizeGrip(HtTopLeft, Cursors.SizeNWSE);
        AddResizeGrip(HtTopRight, Cursors.SizeNESW);
        AddResizeGrip(HtBottomLeft, Cursors.SizeNESW);
        AddResizeGrip(HtBottomRight, Cursors.SizeNWSE);
        LayoutResizeGrips();
    }

    private void AddResizeGrip(int hitTest, Cursor cursor)
    {
        var grip = new ResizeGrip(hitTest, cursor);
        _resizeGrips.Add(grip);
        Controls.Add(grip);
        grip.BringToFront();
    }

    private void LayoutResizeGrips()
    {
        if (ClientSize.Width <= 0 || ClientSize.Height <= 0)
            return;

        var width = ClientSize.Width;
        var height = ClientSize.Height;
        var size = ResizeBorder;

        foreach (var grip in _resizeGrips)
        {
            grip.Bounds = grip.HitTest switch
            {
                HtTop => new Rectangle(size, 0, Math.Max(0, width - size * 2), size),
                HtBottom => new Rectangle(size, Math.Max(0, height - size), Math.Max(0, width - size * 2), size),
                HtLeft => new Rectangle(0, size, size, Math.Max(0, height - size * 2)),
                HtRight => new Rectangle(Math.Max(0, width - size), size, size, Math.Max(0, height - size * 2)),
                HtTopLeft => new Rectangle(0, 0, size, size),
                HtTopRight => new Rectangle(Math.Max(0, width - size), 0, size, size),
                HtBottomLeft => new Rectangle(0, Math.Max(0, height - size), size, size),
                HtBottomRight => new Rectangle(Math.Max(0, width - size), Math.Max(0, height - size), size, size),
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
        await LoadRememberedPackageAsync();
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

            // The page disables these while busy, but a queued click can still arrive. Two file
            // operations must never overlap on the same game directory.
            var changesFiles = type is "selectPackage" or "selectPackageFolder" or "downloadLatest"
                or "installCurrent" or "installAll" or "restore" or "uninstall" or "removeGame" or "setProxy"
                or "collectDiagnostics";
            if (_busy && changesFiles)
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
                case "downloadLatest":
                    await DownloadLatestAsync();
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

    private async Task LoadRememberedPackageAsync()
    {
        var candidates = new List<string>();
        if (!string.IsNullOrWhiteSpace(_settings.LastPackagePath))
            candidates.Add(_settings.LastPackagePath!);
        candidates.Add(Path.Combine(AppContext.BaseDirectory, "packages"));
        candidates.Add(Path.Combine(AppContext.BaseDirectory, "..", "packages"));

        foreach (var candidate in candidates.Where(Path.Exists))
        {
            try
            {
                _package = await PackageService.LoadFromPathAsync(candidate);
                _settings.LastPackagePath = _package.RootDirectory;
                ReportPackageWarnings(_package);
                RefreshGameList();
                AppendLog($"已载入更新包：{_package.DisplayName}");
                return;
            }
            catch
            {
                // A stale remembered path should not prevent the UI from opening.
            }
        }

        RefreshGameList();
        AppendLog("尚未载入更新包。请完成第 1 步：选择本地包或下载最新 Release。");
    }

    // ZIP and folder are separate buttons. Chaining the folder dialog behind a cancelled file dialog
    // made "cancel" open a second dialog instead of cancelling.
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

        await LoadPackageAsync(selectedPath);
    }

    private async Task LoadPackageAsync(string path)
    {
        SetBusy(true);
        try
        {
            _package = await PackageService.LoadFromPathAsync(path);
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            ReportPackageWarnings(_package);
            RefreshGameList();
            AppendLog($"已载入：{_package.DisplayName}");
            PostToast("success", $"已准备 {_package.DisplayName}");
        }
        catch (Exception ex)
        {
            ReportError("载入 OptiScaler 包失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task DownloadLatestAsync()
    {
        SetBusy(true);
        try
        {
            var progress = new Progress<string>(AppendLog);
            _package = await PackageService.DownloadLatestAsync(_settings.GitHubApiUrl, progress);
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            ReportPackageWarnings(_package);
            RefreshGameList();
            AppendLog($"已准备更新包：{_package.DisplayName}");
            PostToast("success", $"已准备 {_package.DisplayName}");
        }
        catch (Exception ex)
        {
            ReportError("下载最新包失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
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
            // The caller will show the unresolved-directory warning when no candidate is found.
        }
        catch (DirectoryNotFoundException)
        {
            // The selected directory may disappear while the picker is open.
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

    // Selects the latest bundle in Explorer, or opens the diagnostics folder when there is none yet.
    private void RevealDiagnostics()
    {
        if (!string.IsNullOrWhiteSpace(_lastDiagnosticsPath) && Path.Exists(_lastDiagnosticsPath))
        {
            // Explorer wants the quotes around the path only, not around the whole switch.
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
            PostToast("info", "请先选择或下载一个 OptiScaler 更新包。");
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
            PostToast("info", "请先选择或下载一个 OptiScaler 更新包。");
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
            throw new InvalidOperationException("没有载入更新包。");

        var previousInstalledVersion = profile.InstalledVersion;
        var previousManagedProxyName = profile.ManagedProxyName;
        var previousBackupPath = profile.LastBackupPath;
        var previousUpdatedUtc = profile.LastUpdatedUtc;
        var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
        var result = await InstallerService.InstallAsync(
            _package,
            profile,
            _store,
            progress,
            conflict => ShowProxyConflict(conflict, profile));
        profile.InstalledVersion = result.InstalledVersion;
        profile.ManagedProxyName = result.InstalledProxyName;
        profile.LastBackupPath = result.BackupPath;
        profile.LastUpdatedUtc = DateTimeOffset.UtcNow;
        if (!SaveSettings())
        {
            profile.InstalledVersion = previousInstalledVersion;
            profile.ManagedProxyName = previousManagedProxyName;
            profile.LastBackupPath = previousBackupPath;
            profile.LastUpdatedUtc = previousUpdatedUtc;
            throw new InvalidOperationException($"安装文件已复制，但 settings.json 保存失败。备份仍保留在 {result.BackupPath}。");
        }
        AppendLog($"{profile.Name}：完成，共复制 {result.FilesCopied} 个文件。");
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
            await InstallerService.RestoreAsync(profile, progress);
            profile.InstalledVersion = null;
            profile.ManagedProxyName = null;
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
            string.IsNullOrWhiteSpace(profile.InstalledVersion))
        {
            PostToast("info", "这个游戏没有由管理器安装的 OptiScaler。");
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
        var hasPackage = _package is not null;
        var hasGame = profile is not null;
        var hasValidGame = _settings.Games.Any(x => Directory.Exists(x.InstallDirectory));
        var canInstallCurrent = hasPackage && hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy;
        var canInstallAll = hasPackage && hasValidGame && !_busy;
        var canUninstall = hasGame &&
            (!string.IsNullOrWhiteSpace(profile?.LastBackupPath) ||
             !string.IsNullOrWhiteSpace(profile?.ManagedProxyName) ||
             !string.IsNullOrWhiteSpace(profile?.InstalledVersion)) &&
            !_busy;
        var guidance = _busy
            ? "正在处理，请不要关闭管理器或启动相关游戏。"
            : !hasPackage
                ? "下一步：先选择一个 OptiScaler 更新包。"
                : !hasGame
                    ? "下一步：从左侧添加并选择一个游戏。"
                    : !Directory.Exists(profile!.InstallDirectory)
                        ? "当前游戏目录不存在，请重新添加正确的游戏 EXE。"
                        : "可以安装当前游戏，也可以批量更新左侧所有有效游戏。";

        return new
        {
            busy = _busy,
            maximized = WindowState == FormWindowState.Maximized,
            games = _settings.Games.Select(BuildGameView).ToArray(),
            selectedGameId = _selectedGameId,
            selectedGame = profile is null ? null : BuildGameView(profile),
            package = _package is null
                ? null
                : new
                {
                    version = _package.Version,
                    displayName = _package.DisplayName,
                    source = _package.Source
                },
            guidance,
            diagnostics = new
            {
                lastPath = _lastDiagnosticsPath,
                lastGame = _lastDiagnosticsGame
            },
            logs = _logs.ToArray(),
            can = new
            {
                installCurrent = canInstallCurrent,
                installAll = canInstallAll,
                restore = hasGame && !string.IsNullOrWhiteSpace(profile?.LastBackupPath) && !_busy,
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
        return new
        {
            id = profile.Id,
            name = profile.Name,
            path = profile.DisplayPath,
            exists = Directory.Exists(profile.InstallDirectory),
            installedVersion = profile.InstalledVersion,
            proxyName = profile.ProxyName,
            managedProxyName = profile.ManagedProxyName,
            hasBackup = !string.IsNullOrWhiteSpace(profile.LastBackupPath),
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
        AppendLog($"{title}：{ex.Message}");
        PostToast("error", $"{title}：{ex.Message}");
    }

    private void PushState()
    {
        if (!_webReady || _webView.CoreWebView2 is null || IsDisposed)
            return;
        var message = JsonSerializer.Serialize(new { type = "state", state = BuildState() }, _jsonOptions);
        _webView.CoreWebView2.PostWebMessageAsJson(message);
    }

    private void PostToast(string level, string message)
    {
        if (!_webReady || _webView.CoreWebView2 is null || IsDisposed)
            return;
        var payload = JsonSerializer.Serialize(new { type = "toast", level, message }, _jsonOptions);
        _webView.CoreWebView2.PostWebMessageAsJson(payload);
    }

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

    private void BeginWindowResize(int hitTest)
    {
        if (WindowState == FormWindowState.Maximized)
            return;

        ReleaseCapture();
        SendMessage(Handle, WmNcLButtonDown, (nint)hitTest, 0);
    }

    protected override void WndProc(ref Message message)
    {
        if (message.Msg == WmNcCalcSize)
        {
            // Keep the client area flush with the window while WS_THICKFRAME supplies resize hit testing.
            message.Result = 0;
            return;
        }

        if (message.Msg == WmNcHitTest && WindowState == FormWindowState.Normal)
        {
            var point = PointToClient(Cursor.Position);
            var left = point.X <= ResizeBorder;
            var right = point.X >= ClientSize.Width - ResizeBorder;
            var top = point.Y <= ResizeBorder;
            var bottom = point.Y >= ClientSize.Height - ResizeBorder;

            message.Result = (left, right, top, bottom) switch
            {
                (true, false, true, false) => (nint)HtTopLeft,
                (false, true, true, false) => (nint)HtTopRight,
                (true, false, false, true) => (nint)HtBottomLeft,
                (false, true, false, true) => (nint)HtBottomRight,
                (false, false, true, false) => (nint)HtTop,
                (false, false, false, true) => (nint)HtBottom,
                (true, false, false, false) => (nint)HtLeft,
                (false, true, false, false) => (nint)HtRight,
                _ => (nint)HtClient
            };
            return;
        }

        base.WndProc(ref message);
    }

    private sealed class ResizeGrip : Panel
    {
        public ResizeGrip(int hitTest, Cursor cursor)
        {
            HitTest = hitTest;
            Cursor = cursor;
            BackColor = Color.Transparent;
            TabStop = false;
            SetStyle(ControlStyles.Selectable, false);
        }

        public int HitTest { get; }

        protected override void OnMouseDown(MouseEventArgs eventArgs)
        {
            base.OnMouseDown(eventArgs);
            if (eventArgs.Button == MouseButtons.Left && Parent is MainForm form)
                form.BeginWindowResize(HitTest);
        }
    }
}
