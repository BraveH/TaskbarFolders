// One settings window at a time for a data folder. Two would each write the whole configuration as they
// know it, and the later one would undo what the other had done. A second start hands what it was started
// with to the first, which comes forward and goes where it says.
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

namespace TbfSettings;

public static class OnlyOne
{
    public enum Turn { First, HandedOver, NoAnswer }

    const int Longest = 1 << 16;  // of what is handed over
    static Mutex? held;

    [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(int process);

    // `called` gets what later ones were started with, on a thread of the pool.
    public static Turn Take(string directory, IReadOnlyList<string> arguments, Action<string[]> called)
    {
        var folder = Path.GetFullPath(directory).TrimEnd('\\').ToUpperInvariant();
        var name = "TaskbarFolders.Settings." + Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(folder)))[..16];
        try
        {
            held = new Mutex(true, @"Local\" + name, out var first);
            if (!first) return HandOver(name, arguments) ? Turn.HandedOver : Turn.NoAnswer;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or WaitHandleCannotBeOpenedException)
        {
            return Turn.First;  // something else has that name: better a second window than none
        }
        _ = Listen(name, called);
        return Turn.First;
    }

    static bool HandOver(string name, IReadOnlyList<string> arguments)
    {
        try
        {
            using var pipe = new NamedPipeClientStream(".", name, PipeDirection.Out, PipeOptions.CurrentUserOnly);
            pipe.Connect(5000);  // it may only just be starting itself
            AllowSetForegroundWindow(-1);  // the start was the user's: what it may do, the other may
            pipe.Write(Encoding.UTF8.GetBytes(string.Join('\0', arguments)));
            return true;
        }
        catch (Exception e) when (e is IOException or TimeoutException or UnauthorizedAccessException) { return false; }
    }

    // One at a time, from this user only, and none that dawdles or goes on for ever.
    static async Task Listen(string name, Action<string[]> called)
    {
        while (true)
        {
            try
            {
                await using var pipe = new NamedPipeServerStream(name, PipeDirection.In, 1, PipeTransmissionMode.Byte,
                    PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly);
                await pipe.WaitForConnectionAsync().ConfigureAwait(false);
                using var patience = new CancellationTokenSource(TimeSpan.FromSeconds(3));
                var bytes = new byte[Longest];
                var length = 0;
                for (int read; length < bytes.Length &&
                               (read = await pipe.ReadAsync(bytes.AsMemory(length), patience.Token).ConfigureAwait(false)) > 0;)
                    length += read;
                called(Encoding.UTF8.GetString(bytes, 0, length).Split('\0'));
            }
            catch (Exception e) when (e is IOException or OperationCanceledException or UnauthorizedAccessException)
            {
                await Task.Delay(500).ConfigureAwait(false);
            }
        }
    }
}
