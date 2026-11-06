using System.Diagnostics;
using System.Drawing.Drawing2D;

namespace DLSS5Manager;

public sealed class MainForm : Form
{
    private readonly AppStore _store = new();
    private readonly ManagerSettings _settings;
    private readonly DataGridView _gamesGrid = new();
    private readonly Label _packageLabel = new();
    private readonly Label _statusLabel = new();
    private readonly RichTextBox _logBox = new();
    private readonly List<Button> _actionButtons = [];
    private PackageInfo? _package;
    private bool _busy;

    public MainForm()
    {
        _settings = _store.Load();
        BuildUi();
        FormClosed += (_, _) => SaveSettings();
        Shown += async (_, _) => await LoadRememberedPackageAsync();
    }

    private void BuildUi()
    {
        Text = "DLSS 5 Manager · OptiScaler 多游戏管理器";
        StartPosition = FormStartPosition.CenterScreen;
        MinimumSize = new Size(980, 620);
        ClientSize = new Size(1180, 740);
        BackColor = Color.FromArgb(24, 27, 33);
        ForeColor = Color.FromArgb(235, 238, 242);
        Font = new Font("Segoe UI", 9.5F);

        var header = new Panel
        {
            Dock = DockStyle.Top,
            Height = 116,
            BackColor = Color.FromArgb(31, 36, 44),
            Padding = new Padding(22, 16, 22, 12)
        };
        Controls.Add(header);

        var title = new Label
        {
            AutoSize = true,
            Text = "DLSS 5 Manager",
            Font = new Font("Segoe UI Semibold", 20F),
            ForeColor = Color.White,
            Location = new Point(22, 13)
        };
        header.Controls.Add(title);

        var subtitle = new Label
        {
            AutoSize = true,
            Text = "集中管理多个游戏的 OptiScaler 安装、备份与更新",
            ForeColor = Color.FromArgb(170, 180, 193),
            Location = new Point(25, 52)
        };
        header.Controls.Add(subtitle);

        var buttonPanel = new FlowLayoutPanel
        {
            Dock = DockStyle.Bottom,
            Height = 39,
            FlowDirection = FlowDirection.LeftToRight,
            WrapContents = false,
            BackColor = Color.Transparent
        };
        header.Controls.Add(buttonPanel);

        AddButton(buttonPanel, "添加游戏", AddGame_Click, 92);
        AddButton(buttonPanel, "移除记录", RemoveGame_Click, 92);
        AddButton(buttonPanel, "设置代理", SetProxy_Click, 92);
        AddButton(buttonPanel, "选择更新包", SelectPackage_Click, 108);
        AddButton(buttonPanel, "下载最新", DownloadLatest_Click, 92);
        AddButton(buttonPanel, "安装 / 更新", InstallSelected_Click, 104, primary: true);
        AddButton(buttonPanel, "更新全部", InstallAll_Click, 92, primary: true);
        AddButton(buttonPanel, "恢复 / 卸载", Restore_Click, 104);
        AddButton(buttonPanel, "打开目录", OpenFolder_Click, 92);

        var packagePanel = new Panel
        {
            Dock = DockStyle.Top,
            Height = 54,
            BackColor = Color.FromArgb(39, 45, 55),
            Padding = new Padding(22, 9, 22, 8)
        };
        Controls.Add(packagePanel);

        _packageLabel.AutoSize = false;
        _packageLabel.Dock = DockStyle.Fill;
        _packageLabel.TextAlign = ContentAlignment.MiddleLeft;
        _packageLabel.ForeColor = Color.FromArgb(203, 213, 224);
        _packageLabel.Text = "更新包：未选择（可选择本地 ZIP/目录，或下载 GitHub 最新 Release）";
        packagePanel.Controls.Add(_packageLabel);

        var center = new SplitContainer
        {
            Dock = DockStyle.Fill,
            Orientation = Orientation.Horizontal,
            SplitterDistance = 405,
            BackColor = Color.FromArgb(24, 27, 33),
            Panel1MinSize = 220,
            Panel2MinSize = 120
        };
        Controls.Add(center);
        center.BringToFront();

        ConfigureGrid();
        center.Panel1.Padding = new Padding(18, 16, 18, 10);
        center.Panel1.Controls.Add(_gamesGrid);

        var logHeader = new Label
        {
            Dock = DockStyle.Top,
            Height = 27,
            Text = "操作日志",
            ForeColor = Color.FromArgb(170, 180, 193),
            Padding = new Padding(0, 3, 0, 0)
        };
        center.Panel2.Padding = new Padding(18, 4, 18, 14);
        center.Panel2.Controls.Add(_logBox);
        center.Panel2.Controls.Add(logHeader);

        _logBox.Dock = DockStyle.Fill;
        _logBox.ReadOnly = true;
        _logBox.BackColor = Color.FromArgb(17, 20, 25);
        _logBox.ForeColor = Color.FromArgb(194, 204, 216);
        _logBox.BorderStyle = BorderStyle.FixedSingle;
        _logBox.Font = new Font("Consolas", 9F);
        _logBox.DetectUrls = false;

        var footer = new Panel
        {
            Dock = DockStyle.Bottom,
            Height = 31,
            BackColor = Color.FromArgb(31, 36, 44),
            Padding = new Padding(18, 5, 18, 5)
        };
        Controls.Add(footer);
        _statusLabel.Dock = DockStyle.Fill;
        _statusLabel.TextAlign = ContentAlignment.MiddleLeft;
        _statusLabel.ForeColor = Color.FromArgb(154, 166, 180);
        _statusLabel.Text = "就绪";
        footer.Controls.Add(_statusLabel);
    }

    private void ConfigureGrid()
    {
        _gamesGrid.Dock = DockStyle.Fill;
        _gamesGrid.BackgroundColor = Color.FromArgb(30, 34, 41);
        _gamesGrid.BorderStyle = BorderStyle.FixedSingle;
        _gamesGrid.GridColor = Color.FromArgb(53, 60, 71);
        _gamesGrid.ForeColor = Color.FromArgb(28, 31, 36);
        _gamesGrid.EnableHeadersVisualStyles = false;
        _gamesGrid.ColumnHeadersDefaultCellStyle = new DataGridViewCellStyle
        {
            BackColor = Color.FromArgb(52, 60, 72),
            ForeColor = Color.White,
            SelectionBackColor = Color.FromArgb(52, 60, 72),
            Font = new Font("Segoe UI Semibold", 9F),
            Padding = new Padding(4, 5, 4, 5)
        };
        _gamesGrid.DefaultCellStyle = new DataGridViewCellStyle
        {
            BackColor = Color.FromArgb(242, 244, 247),
            ForeColor = Color.FromArgb(35, 39, 45),
            SelectionBackColor = Color.FromArgb(204, 224, 249),
            SelectionForeColor = Color.FromArgb(20, 28, 38),
            Padding = new Padding(4, 3, 4, 3)
        };
        _gamesGrid.AlternatingRowsDefaultCellStyle = new DataGridViewCellStyle
        {
            BackColor = Color.FromArgb(229, 233, 239),
            ForeColor = Color.FromArgb(35, 39, 45),
            SelectionBackColor = Color.FromArgb(204, 224, 249),
            SelectionForeColor = Color.FromArgb(20, 28, 38)
        };
        _gamesGrid.RowHeadersVisible = false;
        _gamesGrid.AllowUserToAddRows = false;
        _gamesGrid.AllowUserToDeleteRows = false;
        _gamesGrid.AllowUserToResizeRows = false;
        _gamesGrid.ReadOnly = true;
        _gamesGrid.MultiSelect = false;
        _gamesGrid.SelectionMode = DataGridViewSelectionMode.FullRowSelect;
        _gamesGrid.AutoSizeRowsMode = DataGridViewAutoSizeRowsMode.None;
        _gamesGrid.RowTemplate.Height = 34;
        _gamesGrid.Columns.Add(new DataGridViewTextBoxColumn { Name = "Game", HeaderText = "游戏", Width = 190 });
        _gamesGrid.Columns.Add(new DataGridViewTextBoxColumn { Name = "Exe", HeaderText = "可执行文件", Width = 225 });
        _gamesGrid.Columns.Add(new DataGridViewTextBoxColumn { Name = "Version", HeaderText = "已安装版本", Width = 125 });
        _gamesGrid.Columns.Add(new DataGridViewTextBoxColumn { Name = "Proxy", HeaderText = "代理 DLL", Width = 110 });
        _gamesGrid.Columns.Add(new DataGridViewTextBoxColumn { Name = "Status", HeaderText = "状态", AutoSizeMode = DataGridViewAutoSizeColumnMode.Fill });
        _gamesGrid.CellDoubleClick += (_, _) => OpenFolder_Click(this, EventArgs.Empty);
    }

    private void AddButton(Control parent, string text, EventHandler handler, int width, bool primary = false)
    {
        var button = new Button
        {
            Text = text,
            Width = width,
            Height = 32,
            FlatStyle = FlatStyle.Flat,
            BackColor = primary ? Color.FromArgb(34, 114, 196) : Color.FromArgb(58, 67, 80),
            ForeColor = Color.White,
            Margin = new Padding(0, 3, 8, 2),
            Cursor = Cursors.Hand
        };
        button.FlatAppearance.BorderColor = primary ? Color.FromArgb(62, 141, 221) : Color.FromArgb(82, 94, 111);
        button.FlatAppearance.MouseOverBackColor = primary ? Color.FromArgb(43, 133, 222) : Color.FromArgb(72, 83, 99);
        button.Click += handler;
        parent.Controls.Add(button);
        _actionButtons.Add(button);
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
                UpdatePackageLabel();
                RefreshGrid();
                AppendLog($"已载入更新包：{_package.DisplayName}");
                return;
            }
            catch
            {
                // Try the next candidate. A stale path should not prevent the UI from opening.
            }
        }

        RefreshGrid();
        AppendLog("尚未载入更新包。请选择本地 ZIP/目录，或点击“下载最新”。");
    }

    private async void SelectPackage_Click(object? sender, EventArgs e)
    {
        using var fileDialog = new OpenFileDialog
        {
            Filter = "OptiScaler 包 (*.zip)|*.zip|所有文件 (*.*)|*.*",
            Title = "选择 OptiScaler ZIP 包",
            CheckFileExists = true,
            Multiselect = false,
            RestoreDirectory = true
        };

        string? selectedPath = fileDialog.ShowDialog(this) == DialogResult.OK ? fileDialog.FileName : null;
        if (selectedPath is null)
        {
            using var folderDialog = new FolderBrowserDialog
            {
                Description = "也可以直接选择已解压的 OptiScaler 包目录",
                UseDescriptionForTitle = true,
                ShowNewFolderButton = false
            };
            if (folderDialog.ShowDialog(this) == DialogResult.OK)
                selectedPath = folderDialog.SelectedPath;
        }
        if (selectedPath is null)
            return;

        await LoadPackageAsync(selectedPath);
    }

    private async void DownloadLatest_Click(object? sender, EventArgs e)
    {
        SetBusy(true);
        try
        {
            var progress = new Progress<string>(AppendLog);
            _package = await PackageService.DownloadLatestAsync(_settings.GitHubApiUrl, progress);
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            UpdatePackageLabel();
            RefreshGrid();
            AppendLog($"已准备更新包：{_package.DisplayName}");
        }
        catch (Exception ex)
        {
            ShowError("下载最新包失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task LoadPackageAsync(string path)
    {
        SetBusy(true);
        try
        {
            _package = await PackageService.LoadFromPathAsync(path);
            _settings.LastPackagePath = _package.RootDirectory;
            SaveSettings();
            UpdatePackageLabel();
            RefreshGrid();
            AppendLog($"已载入：{_package.DisplayName}");
        }
        catch (Exception ex)
        {
            ShowError("载入 OptiScaler 包失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void AddGame_Click(object? sender, EventArgs e)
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
        var directory = Path.GetDirectoryName(exePath)!;
        var existing = _settings.Games.FirstOrDefault(x =>
            string.Equals(Path.GetFullPath(x.GameExePath), exePath, StringComparison.OrdinalIgnoreCase));
        if (existing is not null)
        {
            SelectProfile(existing);
            AppendLog($"游戏已经在列表中：{existing.Name}");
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
        SaveSettings();
        RefreshGrid();
        SelectProfile(profile);
        AppendLog($"已添加游戏：{profile.Name}");
    }

    private void RemoveGame_Click(object? sender, EventArgs e)
    {
        var profile = SelectedProfile();
        if (profile is null)
            return;
        if (MessageBox.Show(this, $"从管理器移除“{profile.Name}”记录？\n不会删除游戏文件。", "确认移除", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
            return;

        _settings.Games.Remove(profile);
        SaveSettings();
        RefreshGrid();
        AppendLog($"已移除记录：{profile.Name}");
    }

    private void SetProxy_Click(object? sender, EventArgs e)
    {
        var profile = SelectedProfile();
        if (profile is null)
            return;

        using var dialog = new Form
        {
            Text = "设置代理 DLL",
            StartPosition = FormStartPosition.CenterParent,
            ClientSize = new Size(360, 145),
            FormBorderStyle = FormBorderStyle.FixedDialog,
            MaximizeBox = false,
            MinimizeBox = false,
            BackColor = Color.FromArgb(31, 36, 44),
            ForeColor = Color.White
        };
        var label = new Label { Text = "选择游戏加载 OptiScaler 时使用的代理文件名：", AutoSize = true, Location = new Point(18, 18) };
        var combo = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(18, 49), Width = 200 };
        combo.Items.AddRange(["dxgi.dll", "winmm.dll", "version.dll", "d3d12.dll", "dbghelp.dll", "wininet.dll", "winhttp.dll", "nvapi64.dll", "nvngx.dll"]);
        combo.SelectedItem = profile.ProxyName;
        var ok = new Button { Text = "确定", DialogResult = DialogResult.OK, Location = new Point(235, 48), Width = 90, Height = 30, FlatStyle = FlatStyle.Flat, BackColor = Color.FromArgb(34, 114, 196), ForeColor = Color.White };
        dialog.Controls.AddRange([label, combo, ok]);
        dialog.AcceptButton = ok;
        if (dialog.ShowDialog(this) != DialogResult.OK || combo.SelectedItem is not string proxy)
            return;

        profile.ProxyName = proxy;
        SaveSettings();
        RefreshGrid();
        AppendLog($"{profile.Name} 的代理文件已设置为 {proxy}");
    }

    private async void InstallSelected_Click(object? sender, EventArgs e)
    {
        var profile = SelectedProfile();
        if (profile is null)
        {
            MessageBox.Show(this, "请先选择一个游戏。", "没有选择游戏", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        await InstallProfileAsync(profile);
    }

    private async void InstallAll_Click(object? sender, EventArgs e)
    {
        if (_package is null)
        {
            MessageBox.Show(this, "请先选择或下载一个 OptiScaler 更新包。", "没有更新包", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        var profiles = _settings.Games.Where(x => Directory.Exists(x.InstallDirectory)).ToList();
        if (profiles.Count == 0)
        {
            MessageBox.Show(this, "列表中没有有效的游戏目录。", "没有可更新的游戏", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        if (MessageBox.Show(this, $"将使用 {_package.DisplayName} 更新 {profiles.Count} 个游戏。\n每个游戏会先创建可恢复备份。继续？", "确认批量更新", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
            return;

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
            RefreshGrid();
            MessageBox.Show(this, $"批量更新完成。\n成功：{success}\n失败：{failed}", "更新完成", MessageBoxButtons.OK, failed == 0 ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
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
            MessageBox.Show(this, "请先选择或下载一个 OptiScaler 更新包。", "没有更新包", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        SetBusy(true);
        try
        {
            await InstallProfileCoreAsync(profile);
            SaveSettings();
            RefreshGrid();
            MessageBox.Show(this, $"已完成 {profile.Name} 的安装/更新。\n版本：{profile.InstalledVersion}\n备份：{profile.LastBackupPath}", "操作完成", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
        catch (Exception ex)
        {
            ShowError("安装或更新失败", ex);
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
        var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
        var result = await InstallerService.InstallAsync(_package, profile, _store, progress);
        profile.InstalledVersion = result.InstalledVersion;
        profile.LastBackupPath = result.BackupPath;
        profile.LastUpdatedUtc = DateTimeOffset.UtcNow;
        AppendLog($"{profile.Name}：完成，共复制 {result.FilesCopied} 个文件。");
    }

    private async void Restore_Click(object? sender, EventArgs e)
    {
        var profile = SelectedProfile();
        if (profile is null)
            return;
        if (string.IsNullOrWhiteSpace(profile.LastBackupPath))
        {
            MessageBox.Show(this, "这个游戏没有由管理器创建的备份。", "无法恢复", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        if (MessageBox.Show(this, $"恢复“{profile.Name}”安装前的文件？\n当前 OptiScaler 文件会被移除或覆盖。", "确认恢复 / 卸载", MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)
            return;

        SetBusy(true);
        try
        {
            var progress = new Progress<string>(message => AppendLog($"{profile.Name}：{message}"));
            await InstallerService.RestoreAsync(profile, progress);
            profile.InstalledVersion = null;
            profile.LastBackupPath = null;
            SaveSettings();
            RefreshGrid();
        }
        catch (Exception ex)
        {
            ShowError("恢复失败", ex);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void OpenFolder_Click(object? sender, EventArgs e)
    {
        var profile = SelectedProfile();
        if (profile is null || !Directory.Exists(profile.InstallDirectory))
            return;
        Process.Start(new ProcessStartInfo
        {
            FileName = profile.InstallDirectory,
            UseShellExecute = true
        });
    }

    private GameProfile? SelectedProfile()
    {
        return _gamesGrid.CurrentRow?.Tag as GameProfile;
    }

    private void SelectProfile(GameProfile profile)
    {
        foreach (DataGridViewRow row in _gamesGrid.Rows)
        {
            if (ReferenceEquals(row.Tag, profile))
            {
                row.Selected = true;
                _gamesGrid.CurrentCell = row.Cells[0];
                break;
            }
        }
    }

    private void RefreshGrid()
    {
        _gamesGrid.Rows.Clear();
        foreach (var profile in _settings.Games)
        {
            profile.InstalledVersion = InstallerService.DetectInstalledVersion(profile);
            var status = GetStatus(profile);
            var rowIndex = _gamesGrid.Rows.Add(
                profile.Name,
                Path.GetFileName(profile.GameExePath),
                profile.InstalledVersion ?? "未安装",
                profile.ProxyName,
                status);
            _gamesGrid.Rows[rowIndex].Tag = profile;
        }
        UpdatePackageLabel();
    }

    private string GetStatus(GameProfile profile)
    {
        if (!Directory.Exists(profile.InstallDirectory))
            return "路径不存在";
        if (string.IsNullOrWhiteSpace(profile.InstalledVersion))
            return _package is null ? "未安装" : "可安装";
        if (_package is null)
            return "已安装";
        return profile.InstalledVersion.Equals(_package.Version, StringComparison.OrdinalIgnoreCase) ? "已是最新" : "可更新";
    }

    private void UpdatePackageLabel()
    {
        _packageLabel.Text = _package is null
            ? "更新包：未选择（可选择本地 ZIP/目录，或下载 GitHub 最新 Release）"
            : $"更新包：{_package.DisplayName}    来源：{_package.Source}";
    }

    private void SetBusy(bool busy)
    {
        _busy = busy;
        foreach (var button in _actionButtons)
            button.Enabled = !busy;
        Cursor = busy ? Cursors.WaitCursor : Cursors.Default;
        _statusLabel.Text = busy ? "正在处理，请稍候..." : "就绪";
    }

    private void SaveSettings()
    {
        try
        {
            _store.Save(_settings);
        }
        catch (Exception ex)
        {
            AppendLog($"保存管理器设置失败：{ex.Message}");
        }
    }

    private void AppendLog(string message)
    {
        if (IsDisposed)
            return;
        var line = $"[{DateTime.Now:HH:mm:ss}] {message}";
        _logBox.AppendText(line + Environment.NewLine);
        _logBox.SelectionStart = _logBox.TextLength;
        _logBox.ScrollToCaret();
    }

    private void ShowError(string title, Exception ex)
    {
        AppendLog($"{title}：{ex.Message}");
        MessageBox.Show(this, ex.Message, title, MessageBoxButtons.OK, MessageBoxIcon.Error);
    }
}
