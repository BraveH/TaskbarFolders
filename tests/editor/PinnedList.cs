// In place of editor\PinnedList.cs, so that no test can reach the pins of this computer.
namespace TbfSettings;

public static class PinnedList
{
    public static List<(string AppId, string Path)> Now = new();  // put in as a whole where another thread reads it

    public static List<string>? AppIds() => Now.Select(pin => pin.AppId).ToList();
    public static List<(string AppId, string Path)>? Pins() => Now.ToList();
    public static bool Unpin(string appId) => Now.RemoveAll(pin => pin.AppId.Equals(appId, StringComparison.OrdinalIgnoreCase)) > 0;
}
