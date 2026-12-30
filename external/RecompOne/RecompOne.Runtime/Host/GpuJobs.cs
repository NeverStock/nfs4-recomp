using System.Collections.Concurrent;

namespace RecompOne.Runtime.Host;

public static class GpuJobs
{
    private sealed class Job
    {
        public Action? Work;
        public bool Completed;
        public Exception? Error;
    }
    
    private static readonly ConcurrentQueue<Job> _queue = new();
    private static readonly ConcurrentBag<Job> _spare = [];
    private static readonly AutoResetEvent _wake = new(false);
    internal static void Wake() => _wake.Set();
    internal static void WaitForWork() => _wake.WaitOne(2);
    
    private static int _owner = -1;
    
    public static bool Claimed => _owner >= 0;
    
    public static bool IsOwner => _owner == Environment.CurrentManagedThreadId;
    
    public static void Claim()
    {
        _owner = Environment.CurrentManagedThreadId;
    }
    
    public static void Run(Action work)
    {
        if (!Claimed || IsOwner)
        {
            work();
            return;
        }
        
        if (!_spare.TryTake(out var job)) job = new Job();
        
        job.Work = work;
        job.Error = null;
        // The waiter returns this job to the pool. Don't let the next user
        // reset its completion state while the GPU thread is still signalling it.
        lock (job)
        {
            job.Completed = false;
            _queue.Enqueue(job);
            Wake();
            while (!job.Completed) Monitor.Wait(job);
        }
        
        var error = job.Error;
        job.Work = null;
        _spare.Add(job);
        
        if (error != null) throw new InvalidOperationException("GPU job failed", error);
    }
    
    public static void Drain()
    {
        while (_queue.TryDequeue(out var job))
        {
            try
            {
                job.Work?.Invoke();
            }
            catch (Exception e)
            {
                job.Error = e;
            }
            
            lock (job)
            {
                job.Completed = true;
                Monitor.Pulse(job);
            }
        }
    }
}
