using System.Diagnostics;
using System.Text;
using System.Text.RegularExpressions;

namespace DLSS5Manager;

public sealed record ConfigEntry(string Section, string Key, string? Value, string Template, string Description);

/// <summary>From 是界面打开时看到的值，用来发现期间被游戏内菜单改过的项；null 表示文件里没有这一项。</summary>
public sealed record ConfigChange(string Section, string Key, string? From, string Value);

/// <summary>按行编辑 OptiScaler.ini：只动被修改的那几行，注释、顺序、编码和换行都保持原样。</summary>
public sealed partial class IniDocument
{
    private readonly List<string> _lines;
    private readonly string _newLine;
    private readonly bool _bom;

    private IniDocument(List<string> lines, string newLine, bool bom)
    {
        _lines = lines;
        _newLine = newLine;
        _bom = bom;
    }

    [GeneratedRegex(@"^\s*\[([^\]]+)\]")]
    private static partial Regex SectionLine();

    // Core 的解析器不支持行尾注释，等号后面的内容全部是值
    [GeneratedRegex(@"^(\s*([^;#\[\s=][^=]*?)\s*=[ \t]*)(.*?)\s*$")]
    private static partial Regex KeyLine();

    public static IniDocument Load(string path)
    {
        var bytes = File.ReadAllBytes(path);
        var bom = bytes.AsSpan().StartsWith(Encoding.UTF8.Preamble);
        string text;
        try
        {
            text = new UTF8Encoding(false, true).GetString(bytes, bom ? 3 : 0, bytes.Length - (bom ? 3 : 0));
        }
        catch (DecoderFallbackException)
        {
            throw new InvalidDataException("OptiScaler.ini 不是 UTF-8 文本，管理器无法安全修改它。");
        }
        if (text.Contains('\0'))
            throw new InvalidDataException("OptiScaler.ini 不是 UTF-8 文本，管理器无法安全修改它。");
        var newLine = text.Contains("\r\n") || !text.Contains('\n') ? "\r\n" : "\n";
        return new IniDocument([.. text.Split('\n').Select(x => x.TrimEnd('\r'))], newLine, bom);
    }

    public IEnumerable<(string Section, string Key, string Value, string Description)> Entries()
    {
        var section = string.Empty;
        var comments = new List<string>();
        var shared = string.Empty;
        foreach (var line in _lines)
        {
            var trimmed = line.Trim();
            if (SectionLine().Match(line) is { Success: true } header)
            {
                section = header.Groups[1].Value.Trim();
                comments.Clear();
                shared = string.Empty;
            }
            else if (trimmed.StartsWith(';') || trimmed.StartsWith('#'))
            {
                var comment = trimmed.TrimStart(';', '#').Trim();
                if (comment.Trim('-', '=').Length > 0)
                    comments.Add(comment);
            }
            else if (KeyLine().Match(line) is { Success: true } entry)
            {
                // 连续的几个键共用上方同一段说明
                if (comments.Count > 0)
                    shared = string.Join('\n', comments);
                comments.Clear();
                yield return (section, entry.Groups[2].Value, entry.Groups[3].Value, shared);
            }
            else
            {
                comments.Clear();
                shared = string.Empty;
            }
        }
    }

    public string? Get(string section, string key) => Find(section, key) is var index && index >= 0
        ? KeyLine().Match(_lines[index]).Groups[3].Value
        : null;

    public void Set(string section, string key, string value)
    {
        var index = Find(section, key);
        if (index >= 0)
        {
            _lines[index] = KeyLine().Match(_lines[index]).Groups[1].Value + value;
            return;
        }

        var (start, end) = SectionRange(section);
        if (start < 0)
        {
            while (_lines.Count > 0 && string.IsNullOrWhiteSpace(_lines[^1]))
                _lines.RemoveAt(_lines.Count - 1);
            if (_lines.Count > 0)
                _lines.Add(string.Empty);
            _lines.AddRange([$"[{section}]", $"{key}={value}", string.Empty]);
            return;
        }
        // 接在本节最后一个键后面，避免落到下一节的分隔注释里
        var insert = start + 1;
        for (var i = start + 1; i < end; i++)
        {
            if (KeyLine().IsMatch(_lines[i]))
                insert = i + 1;
        }
        _lines.Insert(insert, $"{key}={value}");
    }

    public void Save(string path)
    {
        var temporary = path + ".dlss5manager.tmp";
        try
        {
            File.WriteAllText(temporary, string.Join(_newLine, _lines), new UTF8Encoding(_bom));
            // 先写完整的临时文件再替换，中途失败不会留下半份配置
            File.Replace(temporary, path, null);
        }
        finally
        {
            File.Delete(temporary);
        }
    }

    // 重复的键以最后一个为准，与 Core 一致
    private int Find(string section, string key)
    {
        var current = string.Empty;
        var found = -1;
        for (var i = 0; i < _lines.Count; i++)
        {
            if (SectionLine().Match(_lines[i]) is { Success: true } header)
                current = header.Groups[1].Value.Trim();
            else if (current.Equals(section, StringComparison.OrdinalIgnoreCase) &&
                     KeyLine().Match(_lines[i]) is { Success: true } entry &&
                     entry.Groups[2].Value.Equals(key, StringComparison.OrdinalIgnoreCase))
                found = i;
        }
        return found;
    }

    private (int Start, int End) SectionRange(string section)
    {
        var start = -1;
        for (var i = 0; i < _lines.Count; i++)
        {
            if (SectionLine().Match(_lines[i]) is not { Success: true } header)
                continue;
            if (start >= 0)
                return (start, i);
            if (header.Groups[1].Value.Trim().Equals(section, StringComparison.OrdinalIgnoreCase))
                start = i;
        }
        return (start, _lines.Count);
    }
}

/// <summary>在游戏外查看和修改游戏目录里的 OptiScaler.ini。</summary>
public static class ConfigService
{
    public const string FileName = "OptiScaler.ini";

    public static string PathFor(string directory) => Path.Combine(directory, FileName);

    /// <summary>以 Core 包自带的模板提供说明和可用项，模板之外、文件里已有的项也一并列出。</summary>
    public static IReadOnlyList<ConfigEntry> Read(string directory, string? templatePath)
    {
        var current = IniDocument.Load(PathFor(directory));
        var entries = new List<ConfigEntry>();
        var known = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (templatePath is not null)
        {
            foreach (var item in IniDocument.Load(templatePath).Entries())
            {
                if (known.Add($"{item.Section}\n{item.Key}"))
                    entries.Add(new ConfigEntry(item.Section, item.Key, current.Get(item.Section, item.Key), item.Value, item.Description));
            }
        }
        foreach (var item in current.Entries())
        {
            if (known.Add($"{item.Section}\n{item.Key}"))
                entries.Add(new ConfigEntry(item.Section, item.Key, current.Get(item.Section, item.Key), "auto", item.Description));
        }
        return entries;
    }

    /// <summary>返回打开界面之后被别处改过的项；有冲突时不写入任何内容。</summary>
    public static IReadOnlyList<ConfigChange> Apply(string directory, IReadOnlyList<ConfigChange> changes)
    {
        foreach (var change in changes)
        {
            if (!IsName(change.Section) || !IsName(change.Key))
                throw new InvalidDataException($"配置项名称无效：{change.Section} / {change.Key}");
            if (change.Value.Any(char.IsControl))
                throw new InvalidDataException($"{change.Key} 的值不能包含换行或控制字符。");
        }

        var path = PathFor(directory);
        if (File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint))
            throw new InvalidOperationException("OptiScaler.ini 是符号链接，管理器不会写入。");
        var document = IniDocument.Load(path);
        var conflicts = changes
            .Where(x => !string.Equals(document.Get(x.Section, x.Key), x.From, StringComparison.Ordinal))
            .ToArray();
        if (conflicts.Length > 0)
            return conflicts;

        foreach (var change in changes)
            document.Set(change.Section, change.Key, change.Value.Trim());
        document.Save(path);
        return [];
    }

    /// <summary>反作弊会挡住读取进程路径，所以只按程序名判断。</summary>
    public static bool IsRunning(string gameExePath)
    {
        var name = Path.GetFileNameWithoutExtension(gameExePath);
        if (string.IsNullOrWhiteSpace(name))
            return false;
        var processes = Process.GetProcessesByName(name);
        foreach (var process in processes)
            process.Dispose();
        return processes.Length > 0;
    }

    private static bool IsName(string name) =>
        !string.IsNullOrWhiteSpace(name) && !name.Any(x => char.IsControl(x) || x is '[' or ']' or '=' or ';' or '#');
}
