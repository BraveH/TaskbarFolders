// Files that are there whole or not at all.
using System.IO;

namespace TbfSettings;

public static class Files
{
    // Written beside, onto the disk itself, and then given its name: neither a crash nor a power cut
    // leaves half of it under that name.
    public static void Write(string path, byte[] bytes)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var beside = path + ".new";
        WriteThrough(beside, bytes);
        File.Move(beside, path, overwrite: true);
    }

    public static void WriteThrough(string path, byte[] bytes)
    {
        using var file = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None);
        file.Write(bytes);
        file.Flush(flushToDisk: true);
    }

    // Null if it is not there, or cannot be read just now.
    public static byte[]? Read(string path)
    {
        try { return File.Exists(path) ? File.ReadAllBytes(path) : null; }
        catch (Exception e) when (IsTrouble(e)) { return null; }
    }

    public static bool IsTrouble(Exception e) => e is IOException or UnauthorizedAccessException;
}
