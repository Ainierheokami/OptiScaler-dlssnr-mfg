using System.Diagnostics;
using System.Drawing.Drawing2D;

namespace DLSS5Manager;

public sealed class MainForm : Form
{
    private static readonly Color Canvas = Color.FromArgb(15, 23, 42);
    private static readonly Color Surface = Color.FromArgb(22, 32, 53);
    private static readonly Color SurfaceRaised = Color.FromArgb(30, 42, 66);
    private static readonly Color SurfaceSoft = Color.FromArgb(36, 50, 77);
    private static readonly Color Border = Color.FromArgb(58, 76, 108);
    private static readonly Color TextPrimary = Color.FromArgb(241, 245, 249);
    private static readonly Color TextSecondary = Color.FromArgb(169, 184, 205);
    private static readonly Color Accent = Color.FromArgb(76, 145, 232);
    private static readonly Color AccentHover = Color.FromArgb(92, 164, 246);
    private static readonly Color AccentSoft = Color.FromArgb(35, 71, 117);

    private readonly AppStore _store = new();
    private readonly ManagerSettings _settings;
    private readonly ListBox _gamesList = new();
    private readonly Label _packageLabel = new();
    private readonly Label _packageSource = new();
    private readonly Label _selectedTitle = new();
    private readonly Label _selectedPath = new();
    private readonly Label _selectedVersion = new();
    private readonly Label _selectedProxy = new();
    private readonly Label _selectedStatus = new();
    private readonly Label _hintLabel = new();
    private readonly Label _statusLabel = new();
    private readonly RichTextBox _logBox = new();
    private CardPanel _stepPackage = null!;
    private CardPanel _stepGame = null!;
    private CardPanel _stepAction = null!;
    private readonly Button _installButton;
    private readonly Button _installAllButton;
    private readonly Button _restoreButton;
    private readonly Button _proxyButton;
    private readonly Button _openButton;
    private readonly Button _removeButton;
    private readonly List<Button> _busyButtons = [];
    private PackageInfo? _package;
    private bool _busy;

    public MainForm()
    {
        _settings = _store.Load();
        _installButton = CreateButton("安装 / 更新当前游戏", InstallSelected_Click, 206, 44, primary: true);
        _installAllButton = CreateButton("批量更新所有游戏", InstallAll_Click, 176, 38, primary: true);
        _restoreButton = CreateButton("恢复最近一次备份", Restore_Click, 176, 38);
        _proxyButton = CreateButton("修改代理 DLL", SetProxy_Click, 126, 32);
        _openButton = CreateButton("打开游戏目录", OpenFolder_Click, 126, 32);
        _removeButton = CreateButton("移除记录", RemoveGame_Click, 104, 32);

        BuildUi();
        FormClosed += (_, _) => SaveSettings();
        Shown += async (_, _) => await LoadRememberedPackageAsync();
    }

    private void BuildUi()
    {
        Text = "DLSS 5 Manager · OptiScaler 多游戏管理器";
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96F, 96F);
        MinimumSize = new Size(1080, 700);
        ClientSize = new Size(1240, 820);
        BackColor = Canvas;
        ForeColor = TextPrimary;
        Font = new Font("Segoe UI", 9.5F);

        var header = BuildHeader();
        var body = BuildBody();
        var footer = BuildFooter();
        Controls.Add(body);
        Controls.Add(footer);
        Controls.Add(header);

        RefreshGameList();
        UpdatePackageLabel();
        UpdateGuidance();
    }

    private Panel BuildHeader()
    {
        var header = new Panel
        {
            Dock = DockStyle.Top,
            Height = 152,
            BackColor = Surface,
            Padding = new Padding(26, 16, 26, 15)
        };

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 72));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));

        var top = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        top.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        top.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 205));

        var intro = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        intro.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        intro.RowStyles.Add(new RowStyle(SizeType.Percent, 100));

        var title = new Label
        {
            Dock = DockStyle.Fill,
            Text = "DLSS 5 Manager",
            Font = new Font("Segoe UI Semibold", 23F),
            ForeColor = TextPrimary,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true
        };
        intro.Controls.Add(title, 0, 0);

        var subtitle = new Label
        {
            Dock = DockStyle.Fill,
            Text = "用一个界面管理多个游戏的 OptiScaler 安装、更新与回滚",
            ForeColor = TextSecondary,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true
        };
        intro.Controls.Add(subtitle, 0, 1);

        var badge = new Label
        {
            Dock = DockStyle.Fill,
            Margin = new Padding(14, 5, 0, 5),
            Text = "heokami-050  ·  Windows x64",
            TextAlign = ContentAlignment.MiddleCenter,
            BackColor = AccentSoft,
            ForeColor = Color.FromArgb(190, 220, 255),
            Font = new Font("Segoe UI Semibold", 9F),
            AutoEllipsis = true
        };
        top.Controls.Add(intro, 0, 0);
        top.Controls.Add(badge, 1, 0);
        layout.Controls.Add(top, 0, 0);

        var steps = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 3,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        steps.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.33F));
        steps.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.33F));
        steps.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.34F));
        _stepPackage = CreateStepCard("1", "选择更新包", "选择本地 ZIP，或下载最新版本");
        _stepGame = CreateStepCard("2", "添加游戏", "选择游戏实际加载的 EXE");
        _stepAction = CreateStepCard("3", "安装或更新", "先备份，再复制文件到游戏目录");
        _stepAction.Margin = Padding.Empty;
        steps.Controls.Add(_stepPackage, 0, 0);
        steps.Controls.Add(_stepGame, 1, 0);
        steps.Controls.Add(_stepAction, 2, 0);
        layout.Controls.Add(steps, 0, 1);

        header.Controls.Add(layout);
        return header;
    }

    private Panel BuildBody()
    {
        var body = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = Canvas,
            Padding = new Padding(22, 20, 22, 15)
        };

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 28F));
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 72F));

        var games = BuildGamesCard();
        games.Margin = new Padding(0, 0, 14, 0);
        layout.Controls.Add(games, 0, 0);
        layout.Controls.Add(BuildDetailsArea(), 1, 0);
        body.Controls.Add(layout);
        return body;
    }

    private Control BuildGamesCard()
    {
        var card = CreateCard();
        card.Dock = DockStyle.Fill;

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 4,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 38));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 24));

        var title = CreateSectionTitle("我的游戏", "管理多个游戏");
        layout.Controls.Add(title, 0, 0);

        _gamesList.Dock = DockStyle.Fill;
        _gamesList.Margin = new Padding(0, 8, 0, 8);
        _gamesList.BorderStyle = BorderStyle.FixedSingle;
        _gamesList.BackColor = Color.FromArgb(18, 28, 48);
        _gamesList.ForeColor = TextPrimary;
        _gamesList.Font = new Font("Segoe UI", 10.5F);
        _gamesList.IntegralHeight = false;
        _gamesList.HorizontalScrollbar = true;
        _gamesList.DisplayMember = nameof(GameProfile.Name);
        _gamesList.SelectedIndexChanged += (_, _) =>
        {
            UpdateSelectedGameDetails();
            UpdateGuidance();
        };
        layout.Controls.Add(_gamesList, 0, 1);

        var buttons = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        buttons.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        buttons.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        var add = CreateButton("+ 添加游戏", AddGame_Click, 116, 32, primary: true);
        add.Dock = DockStyle.Fill;
        add.Margin = new Padding(0, 0, 6, 0);
        _removeButton.Dock = DockStyle.Fill;
        _removeButton.Margin = Padding.Empty;
        buttons.Controls.Add(add, 0, 0);
        buttons.Controls.Add(_removeButton, 1, 0);
        layout.Controls.Add(buttons, 0, 2);

        var hint = new Label
        {
            Dock = DockStyle.Fill,
            Text = "双击游戏可打开目录",
            ForeColor = TextSecondary,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true
        };
        layout.Controls.Add(hint, 0, 3);
        _gamesList.DoubleClick += (_, _) => OpenFolder_Click(this, EventArgs.Empty);

        card.Controls.Add(layout);
        return card;
    }

    private Control BuildDetailsArea()
    {
        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 4,
            BackColor = Color.Transparent,
            Padding = Padding.Empty,
            Margin = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 112));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 154));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 172));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.Controls.Add(BuildPackageCard(), 0, 0);
        layout.Controls.Add(BuildSelectedGameCard(), 0, 1);
        layout.Controls.Add(BuildActionsCard(), 0, 2);
        layout.Controls.Add(BuildLogCard(), 0, 3);
        return layout;
    }

    private Control BuildPackageCard()
    {
        var card = CreateCard();
        card.Dock = DockStyle.Fill;
        card.Padding = new Padding(18, 10, 18, 10);

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 30));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.Controls.Add(CreateSectionTitle("更新包", "所有更新都会使用这里选中的版本"), 0, 0);

        var content = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 226F));

        var info = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = new Padding(0, 1, 12, 0),
            Padding = Padding.Empty
        };
        info.RowStyles.Add(new RowStyle(SizeType.Absolute, 24));
        info.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        _packageLabel.Dock = DockStyle.Fill;
        _packageLabel.ForeColor = TextPrimary;
        _packageLabel.Font = new Font("Segoe UI Semibold", 10.5F);
        _packageLabel.TextAlign = ContentAlignment.MiddleLeft;
        _packageLabel.AutoEllipsis = true;
        info.Controls.Add(_packageLabel, 0, 0);
        _packageSource.Dock = DockStyle.Fill;
        _packageSource.ForeColor = TextSecondary;
        _packageSource.TextAlign = ContentAlignment.MiddleLeft;
        _packageSource.AutoEllipsis = true;
        info.Controls.Add(_packageSource, 0, 1);
        content.Controls.Add(info, 0, 0);

        var buttons = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = new Padding(0, 0, 0, 0),
            Padding = Padding.Empty
        };
        buttons.RowStyles.Add(new RowStyle(SizeType.Absolute, 28));
        buttons.RowStyles.Add(new RowStyle(SizeType.Absolute, 28));
        var choose = CreateButton("选择本地包", SelectPackage_Click, 220, 28, primary: true);
        choose.Dock = DockStyle.Fill;
        choose.Margin = new Padding(0, 0, 0, 4);
        var download = CreateButton("下载最新 Release", DownloadLatest_Click, 220, 28);
        download.Dock = DockStyle.Fill;
        download.Margin = Padding.Empty;
        buttons.Controls.Add(choose, 0, 0);
        buttons.Controls.Add(download, 0, 1);
        content.Controls.Add(buttons, 1, 0);

        layout.Controls.Add(content, 0, 1);
        card.Controls.Add(layout);
        return card;
    }

    private Control BuildSelectedGameCard()
    {
        var card = CreateCard();
        card.Dock = DockStyle.Fill;

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.Controls.Add(CreateSectionTitle("当前游戏", "先在左侧选择一个游戏"), 0, 0);

        var content = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 226F));

        var info = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 3,
            BackColor = Color.Transparent,
            Margin = new Padding(0, 0, 12, 0),
            Padding = Padding.Empty
        };
        info.RowStyles.Add(new RowStyle(SizeType.Absolute, 30));
        info.RowStyles.Add(new RowStyle(SizeType.Absolute, 23));
        info.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        _selectedTitle.Dock = DockStyle.Fill;
        _selectedTitle.Font = new Font("Segoe UI Semibold", 14F);
        _selectedTitle.ForeColor = TextPrimary;
        _selectedTitle.TextAlign = ContentAlignment.MiddleLeft;
        _selectedTitle.AutoEllipsis = true;
        info.Controls.Add(_selectedTitle, 0, 0);
        _selectedPath.Dock = DockStyle.Fill;
        _selectedPath.ForeColor = TextSecondary;
        _selectedPath.TextAlign = ContentAlignment.MiddleLeft;
        _selectedPath.AutoEllipsis = true;
        info.Controls.Add(_selectedPath, 0, 1);

        var detailRow = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 3,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = new Padding(0, 5, 0, 0),
            Padding = Padding.Empty
        };
        detailRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.33F));
        detailRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.33F));
        detailRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.34F));
        var versionPill = CreateDetailPill("已安装版本", _selectedVersion);
        versionPill.Dock = DockStyle.Fill;
        var proxyPill = CreateDetailPill("代理 DLL", _selectedProxy);
        proxyPill.Dock = DockStyle.Fill;
        var statusPill = CreateStatusPill(_selectedStatus);
        statusPill.Dock = DockStyle.Fill;
        detailRow.Controls.Add(versionPill, 0, 0);
        detailRow.Controls.Add(proxyPill, 1, 0);
        detailRow.Controls.Add(statusPill, 2, 0);
        info.Controls.Add(detailRow, 0, 2);
        content.Controls.Add(info, 0, 0);

        var buttons = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 3,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        buttons.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        buttons.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        buttons.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        _proxyButton.Dock = DockStyle.Fill;
        _proxyButton.Margin = new Padding(0, 0, 0, 6);
        _openButton.Dock = DockStyle.Fill;
        _openButton.Margin = Padding.Empty;
        buttons.Controls.Add(_proxyButton, 0, 0);
        buttons.Controls.Add(_openButton, 0, 1);
        content.Controls.Add(buttons, 1, 0);

        layout.Controls.Add(content, 0, 1);
        card.Controls.Add(layout);
        return card;
    }

    private Control BuildActionsCard()
    {
        var card = CreateCard();
        card.Dock = DockStyle.Fill;

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 4,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 46));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 40));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.Controls.Add(CreateSectionTitle("开始操作", "管理器会自动备份被替换的文件"), 0, 0);

        var primary = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        primary.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 210F));
        primary.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        _installButton.Dock = DockStyle.Fill;
        _installButton.Margin = new Padding(0, 0, 0, 4);
        primary.Controls.Add(_installButton, 0, 0);
        var primaryHint = new Label
        {
            Dock = DockStyle.Fill,
            Margin = new Padding(12, 0, 0, 4),
            Text = "安装或更新当前游戏\n已有 OptiScaler.ini 会保留",
            ForeColor = TextSecondary,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true
        };
        primary.Controls.Add(primaryHint, 1, 0);
        layout.Controls.Add(primary, 0, 1);

        var secondary = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        secondary.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        secondary.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        _installAllButton.Dock = DockStyle.Fill;
        _installAllButton.Margin = new Padding(0, 0, 6, 0);
        _restoreButton.Dock = DockStyle.Fill;
        _restoreButton.Margin = Padding.Empty;
        secondary.Controls.Add(_installAllButton, 0, 0);
        secondary.Controls.Add(_restoreButton, 1, 0);
        layout.Controls.Add(secondary, 0, 2);

        _hintLabel.Dock = DockStyle.Fill;
        _hintLabel.ForeColor = Color.FromArgb(181, 204, 233);
        _hintLabel.TextAlign = ContentAlignment.MiddleLeft;
        _hintLabel.AutoEllipsis = true;
        layout.Controls.Add(_hintLabel, 0, 3);

        card.Controls.Add(layout);
        return card;
    }

    private Control BuildLogCard()
    {
        var card = CreateCard();
        card.Dock = DockStyle.Fill;

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));

        var header = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = Color.Transparent,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 68F));
        header.Controls.Add(CreateSectionTitle("最近操作", "出现问题时可以把这里的内容复制给我"), 0, 0);
        var clear = CreateButton("清空", (_, _) => _logBox.Clear(), 68, 28);
        clear.Dock = DockStyle.Fill;
        clear.Margin = new Padding(0, 0, 0, 2);
        header.Controls.Add(clear, 1, 0);
        layout.Controls.Add(header, 0, 0);

        _logBox.ReadOnly = true;
        _logBox.Dock = DockStyle.Fill;
        _logBox.Margin = new Padding(0, 8, 0, 0);
        _logBox.BackColor = Color.FromArgb(12, 20, 36);
        _logBox.ForeColor = Color.FromArgb(194, 211, 235);
        _logBox.BorderStyle = BorderStyle.FixedSingle;
        _logBox.Font = new Font("Consolas", 9F);
        _logBox.DetectUrls = false;
        layout.Controls.Add(_logBox, 0, 1);

        card.Controls.Add(layout);
        return card;
    }

    private Panel BuildFooter()
    {
        var footer = new Panel
        {
            Dock = DockStyle.Bottom,
            Height = 31,
            BackColor = Surface,
            Padding = new Padding(22, 5, 22, 5)
        };
        _statusLabel.Dock = DockStyle.Fill;
        _statusLabel.TextAlign = ContentAlignment.MiddleLeft;
        _statusLabel.ForeColor = TextSecondary;
        _statusLabel.Text = "就绪";
        footer.Controls.Add(_statusLabel);
        return footer;
    }

    private CardPanel CreateStepCard(string number, string title, string description)
    {
        var card = new CardPanel
        {
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 8, 0),
            Padding = new Padding(13, 5, 10, 4),
            BackColor = SurfaceRaised,
            BorderColor = Border
        };
        var text = new Label
        {
            Dock = DockStyle.Fill,
            Text = $"{number}  {title}\n    {description}",
            ForeColor = TextSecondary,
            Font = new Font("Segoe UI", 9F),
            AutoEllipsis = true
        };
        card.Controls.Add(text);
        return card;
    }

    private CardPanel CreateCard()
    {
        return new CardPanel
        {
            BackColor = Surface,
            BorderColor = Border,
            Padding = new Padding(18, 14, 18, 14),
            Margin = Padding.Empty
        };
    }

    private Label CreateSectionTitle(string title, string description)
    {
        return new Label
        {
            Dock = DockStyle.Fill,
            Text = $"{title}  ·  {description}",
            ForeColor = TextPrimary,
            Font = new Font("Segoe UI Semibold", 11F),
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true,
            Padding = new Padding(0, 1, 0, 0)
        };
    }

    private Panel CreateDetailPill(string name, Label value)
    {
        var panel = new Panel
        {
            Height = 32,
            Margin = new Padding(0, 0, 8, 0),
            Padding = new Padding(8, 2, 8, 2),
            BackColor = SurfaceSoft
        };
        var caption = new Label
        {
            Dock = DockStyle.Top,
            Height = 13,
            Text = name,
            ForeColor = TextSecondary,
            Font = new Font("Segoe UI", 7.5F),
            AutoEllipsis = true
        };
        value.Dock = DockStyle.Fill;
        value.ForeColor = TextPrimary;
        value.Font = new Font("Segoe UI Semibold", 8.5F);
        value.AutoEllipsis = true;
        panel.Controls.Add(value);
        panel.Controls.Add(caption);
        return panel;
    }

    private Panel CreateStatusPill(Label value)
    {
        var panel = new Panel
        {
            Height = 32,
            Margin = Padding.Empty,
            Padding = new Padding(5, 2, 5, 2),
            BackColor = AccentSoft
        };
        value.Dock = DockStyle.Fill;
        value.TextAlign = ContentAlignment.MiddleCenter;
        value.ForeColor = Color.FromArgb(201, 226, 255);
        value.Font = new Font("Segoe UI Semibold", 8.5F);
        value.AutoEllipsis = true;
        panel.Controls.Add(value);
        return panel;
    }

    private Button CreateButton(string text, EventHandler handler, int width, int height, bool primary = false)
    {
        var button = new Button
        {
            Text = text,
            Width = width,
            Height = height,
            FlatStyle = FlatStyle.Flat,
            BackColor = primary ? Accent : SurfaceSoft,
            ForeColor = Color.White,
            Margin = new Padding(0, 0, 8, 6),
            Cursor = Cursors.Hand,
            UseVisualStyleBackColor = false,
            AutoEllipsis = true,
            TextAlign = ContentAlignment.MiddleCenter
        };
        button.FlatAppearance.BorderColor = primary ? AccentHover : Border;
        button.FlatAppearance.MouseOverBackColor = primary ? AccentHover : Color.FromArgb(48, 66, 99);
        button.Click += handler;
        _busyButtons.Add(button);
        return button;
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
            RefreshGameList();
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
            RefreshGameList();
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
            !string.IsNullOrWhiteSpace(x.GameExePath) &&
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
        RefreshGameList(profile);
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
        RefreshGameList();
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
            ClientSize = new Size(390, 158),
            FormBorderStyle = FormBorderStyle.FixedDialog,
            MaximizeBox = false,
            MinimizeBox = false,
            BackColor = Surface,
            ForeColor = TextPrimary
        };
        var label = new Label { Text = "选择游戏加载 OptiScaler 时使用的代理文件名：", AutoSize = true, Location = new Point(18, 18), ForeColor = TextPrimary };
        var hint = new Label { Text = "通常使用 dxgi.dll；Vulkan / 商店版可能需要其他名称。", AutoSize = true, Location = new Point(18, 42), ForeColor = TextSecondary };
        var combo = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(18, 76), Width = 220, BackColor = SurfaceSoft, ForeColor = TextPrimary };
        combo.Items.AddRange(["dxgi.dll", "winmm.dll", "version.dll", "d3d12.dll", "dbghelp.dll", "wininet.dll", "winhttp.dll", "nvapi64.dll", "nvngx.dll"]);
        combo.SelectedItem = profile.ProxyName;
        var ok = new Button { Text = "确定", DialogResult = DialogResult.OK, Location = new Point(265, 75), Width = 90, Height = 31, FlatStyle = FlatStyle.Flat, BackColor = Accent, ForeColor = Color.White };
        dialog.Controls.AddRange([label, hint, combo, ok]);
        dialog.AcceptButton = ok;
        if (dialog.ShowDialog(this) != DialogResult.OK || combo.SelectedItem is not string proxy)
            return;

        profile.ProxyName = proxy;
        SaveSettings();
        RefreshGameList(profile);
        AppendLog($"{profile.Name} 的代理文件已设置为 {proxy}");
    }

    private async void InstallSelected_Click(object? sender, EventArgs e)
    {
        var profile = SelectedProfile();
        if (profile is null)
        {
            MessageBox.Show(this, "请先完成第 2 步：从左侧添加并选择一个游戏。", "没有选择游戏", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        await InstallProfileAsync(profile);
    }

    private async void InstallAll_Click(object? sender, EventArgs e)
    {
        if (_package is null)
        {
            MessageBox.Show(this, "请先完成第 1 步：选择或下载一个 OptiScaler 更新包。", "没有更新包", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        var profiles = _settings.Games.Where(x => Directory.Exists(x.InstallDirectory)).ToList();
        if (profiles.Count == 0)
        {
            MessageBox.Show(this, "列表中没有有效的游戏目录。请先添加游戏。", "没有可更新的游戏", MessageBoxButtons.OK, MessageBoxIcon.Information);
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
            RefreshGameList();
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
            MessageBox.Show(this, "请先完成第 1 步：选择或下载一个 OptiScaler 更新包。", "没有更新包", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        SetBusy(true);
        try
        {
            await InstallProfileCoreAsync(profile);
            SaveSettings();
            RefreshGameList(profile);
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
            RefreshGameList(profile);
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
        return _gamesList.SelectedItem as GameProfile;
    }

    private void SelectProfile(GameProfile profile)
    {
        for (var index = 0; index < _gamesList.Items.Count; index++)
        {
            if (_gamesList.Items[index] is GameProfile item && item.Id == profile.Id)
            {
                _gamesList.SelectedIndex = index;
                return;
            }
        }
    }

    private void RefreshGameList(GameProfile? keepSelected = null)
    {
        var selectedId = keepSelected?.Id ?? SelectedProfile()?.Id;
        _gamesList.BeginUpdate();
        try
        {
            _gamesList.Items.Clear();
            foreach (var profile in _settings.Games)
            {
                profile.InstalledVersion = InstallerService.DetectInstalledVersion(profile);
                _gamesList.Items.Add(profile);
            }
        }
        finally
        {
            _gamesList.EndUpdate();
        }

        if (selectedId is not null)
        {
            var selected = _settings.Games.FirstOrDefault(x => x.Id == selectedId);
            if (selected is not null)
                SelectProfile(selected);
        }
        if (_gamesList.SelectedIndex < 0 && _gamesList.Items.Count > 0)
            _gamesList.SelectedIndex = 0;
        UpdateSelectedGameDetails();
        UpdateGuidance();
    }

    private void UpdateSelectedGameDetails()
    {
        var profile = SelectedProfile();
        if (profile is null)
        {
            _selectedTitle.Text = "尚未选择游戏";
            _selectedPath.Text = "从左侧添加游戏后，在这里查看安装状态";
            _selectedVersion.Text = "—";
            _selectedProxy.Text = "—";
            SetStatus("等待选择", TextSecondary, SurfaceSoft);
            return;
        }

        profile.InstalledVersion = InstallerService.DetectInstalledVersion(profile);
        _selectedTitle.Text = profile.Name;
        _selectedPath.Text = profile.DisplayPath;
        _selectedVersion.Text = profile.InstalledVersion ?? "未安装";
        _selectedProxy.Text = profile.ProxyName;

        if (!Directory.Exists(profile.InstallDirectory))
            SetStatus("路径不存在", Color.FromArgb(255, 217, 135), Color.FromArgb(91, 70, 26));
        else if (string.IsNullOrWhiteSpace(profile.InstalledVersion))
            SetStatus(_package is null ? "未安装" : "可安装", Color.FromArgb(190, 220, 255), AccentSoft);
        else if (_package is null)
            SetStatus("已安装", Color.FromArgb(190, 220, 255), AccentSoft);
        else if (profile.InstalledVersion.Equals(_package.Version, StringComparison.OrdinalIgnoreCase))
            SetStatus("已是最新", Color.FromArgb(172, 239, 193), Color.FromArgb(28, 81, 57));
        else
            SetStatus("有可用更新", Color.FromArgb(255, 225, 153), Color.FromArgb(93, 72, 22));
    }

    private void SetStatus(string text, Color foreground, Color background)
    {
        _selectedStatus.Text = text;
        _selectedStatus.ForeColor = foreground;
        if (_selectedStatus.Parent is Panel panel)
            panel.BackColor = background;
    }

    private void UpdatePackageLabel()
    {
        if (_package is null)
        {
            _packageLabel.Text = "还没有选择更新包";
            _packageSource.Text = "第 1 步：选择本地 ZIP/目录，或者下载最新 Release";
            return;
        }
        _packageLabel.Text = _package.DisplayName;
        _packageSource.Text = $"来源：{_package.Source}";
    }

    private void UpdateGuidance()
    {
        var profile = SelectedProfile();
        var hasPackage = _package is not null;
        var hasGame = profile is not null;
        var hasValidGame = _settings.Games.Any(x => Directory.Exists(x.InstallDirectory));

        _stepPackage.BackColor = hasPackage ? AccentSoft : SurfaceRaised;
        _stepGame.BackColor = hasGame ? AccentSoft : SurfaceRaised;
        _stepAction.BackColor = hasPackage && hasGame ? AccentSoft : SurfaceRaised;

        if (_busy)
            _hintLabel.Text = "正在处理，请不要关闭管理器或启动相关游戏。";
        else if (!hasPackage)
            _hintLabel.Text = "下一步：先选择一个 OptiScaler 更新包。";
        else if (!hasGame)
            _hintLabel.Text = "下一步：从左侧添加并选择一个游戏。";
        else if (!Directory.Exists(profile!.InstallDirectory))
            _hintLabel.Text = "当前游戏目录不存在，请重新添加正确的游戏 EXE。";
        else
            _hintLabel.Text = "可以安装当前游戏，也可以批量更新左侧所有有效游戏。";

        _installButton.Enabled = hasPackage && hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy;
        _installAllButton.Enabled = hasPackage && hasValidGame && !_busy;
        _restoreButton.Enabled = hasGame && !string.IsNullOrWhiteSpace(profile?.LastBackupPath) && !_busy;
        _proxyButton.Enabled = hasGame && !_busy;
        _openButton.Enabled = hasGame && Directory.Exists(profile?.InstallDirectory) && !_busy;
        _removeButton.Enabled = hasGame && !_busy;
    }

    private void SetBusy(bool busy)
    {
        _busy = busy;
        foreach (var button in _busyButtons)
            button.Enabled = !busy;
        Cursor = busy ? Cursors.WaitCursor : Cursors.Default;
        _statusLabel.Text = busy ? "正在处理，请稍候..." : "就绪";
        UpdateGuidance();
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

    private sealed class CardPanel : Panel
    {
        public Color BorderColor { get; set; } = Border;

        public CardPanel()
        {
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            using var path = new GraphicsPath();
            const int radius = 8;
            var rect = new Rectangle(0, 0, Width - 1, Height - 1);
            path.AddArc(rect.X, rect.Y, radius, radius, 180, 90);
            path.AddArc(rect.Right - radius, rect.Y, radius, radius, 270, 90);
            path.AddArc(rect.Right - radius, rect.Bottom - radius, radius, radius, 0, 90);
            path.AddArc(rect.X, rect.Bottom - radius, radius, radius, 90, 90);
            path.CloseFigure();
            using var pen = new Pen(BorderColor);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            e.Graphics.DrawPath(pen, path);
        }
    }
}
