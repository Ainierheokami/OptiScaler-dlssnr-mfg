namespace DLSS5Manager;

public sealed record RuntimeDownload(string Group, string Version, bool Running, string Stage, int Percent);

/// <summary>
/// 运行库下载队列：限制同时下载数，其余排队，单个失败或取消不影响其他任务。
/// 只能在界面线程上使用，回调也都回到界面线程。
/// </summary>
public sealed class RuntimeDownloadQueue(
    Func<RuntimeItem, IProgress<RuntimeProgress>, CancellationToken, Task> download,
    int maxParallel = 3)
{
    private sealed class Job(RuntimeItem item)
    {
        public RuntimeItem Item { get; } = item;
        public CancellationTokenSource Cancellation { get; } = new();
        public bool Running { get; set; }
        public string Stage { get; set; } = "排队中";
        public int Percent { get; set; }
        public TaskCompletionSource<Exception?> Completion { get; } = new();
    }

    private readonly List<Job> _jobs = [];

    /// <summary>进度或队列内容变化。</summary>
    public event Action? Changed;

    /// <summary>任务结束并已移出队列；异常为空表示成功，OperationCanceledException 表示已取消。</summary>
    public event Action<RuntimeItem, Exception?>? Finished;

    public bool IsActive => _jobs.Count > 0;

    public IReadOnlyList<RuntimeDownload> Snapshot() =>
        _jobs.Select(x => new RuntimeDownload(x.Item.Group, x.Item.Version, x.Running, x.Stage, x.Percent)).ToArray();

    public bool Contains(RuntimeItem item) => Find(item) is not null;

    public bool Enqueue(RuntimeItem item)
    {
        if (Contains(item))
            return false;
        _jobs.Add(new Job(item));
        StartNext();
        Changed?.Invoke();
        return true;
    }

    /// <summary>加入队列（已在队列中则沿用）并等待结束，返回失败原因，成功为空。</summary>
    public Task<Exception?> DownloadAsync(RuntimeItem item)
    {
        Enqueue(item);
        return Find(item)!.Completion.Task;
    }

    public void Cancel(RuntimeItem item)
    {
        if (Find(item) is { } job)
            Cancel(job);
    }

    public void CancelAll()
    {
        // 先取消排队的任务，避免取消运行中的任务时又启动它们
        foreach (var job in _jobs.OrderBy(x => x.Running).ToArray())
            Cancel(job);
    }

    private Job? Find(RuntimeItem item) =>
        _jobs.FirstOrDefault(x => x.Item.Group == item.Group && x.Item.Version == item.Version);

    private void Cancel(Job job)
    {
        if (job.Running)
        {
            // 由 RunAsync 在下载真正停止、暂存文件清理后移出队列
            job.Stage = "正在取消";
            job.Cancellation.Cancel();
            Changed?.Invoke();
        }
        else
        {
            Complete(job, new OperationCanceledException());
        }
    }

    private void StartNext()
    {
        while (_jobs.Count(x => x.Running) < maxParallel && _jobs.FirstOrDefault(x => !x.Running) is { } next)
        {
            next.Running = true;
            next.Stage = "正在连接";
            _ = RunAsync(next);
        }
    }

    private async Task RunAsync(Job job)
    {
        var token = job.Cancellation.Token;
        var progress = new Progress<RuntimeProgress>(value =>
        {
            // 回调可能晚于任务结束或取消才到达
            if (token.IsCancellationRequested || !_jobs.Contains(job))
                return;
            job.Stage = value.Stage;
            job.Percent = value.Percent;
            Changed?.Invoke();
        });

        Exception? failure = null;
        try
        {
            await Task.Run(() => download(job.Item, progress, token), token);
        }
        catch (Exception ex)
        {
            failure = token.IsCancellationRequested ? new OperationCanceledException() : ex;
        }
        Complete(job, failure);
    }

    private void Complete(Job job, Exception? failure)
    {
        _jobs.Remove(job);
        job.Cancellation.Dispose();
        StartNext();
        Finished?.Invoke(job.Item, failure);
        Changed?.Invoke();
        job.Completion.SetResult(failure);
    }
}
