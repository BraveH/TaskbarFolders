# Clicks one folder's pin and then another's, sooner and sooner after the first, in the running explorer:
# whatever the first is in the middle of, the second has to be the folder that is open in the end.
# Needs two folders on the taskbar with different numbers of items.
#
#   .\switch-check.ps1                     each gap three times
#   .\switch-check.ps1 -Gaps 60,120 -Times 5
#
# It moves the pointer and clicks those two pins and nothing else, checking what is under the pointer
# before each click. It waits until the computer has been left alone for a while, stops at once if the
# mouse is moved by someone else, and puts the pointer back.
# Exit code: 0 all switched; 1 some did not; 4 it could not be run.
param([int[]]$Gaps = @(40, 80, 120, 180, 250, 350, 500, 650, 900), [int]$Times = 3, [int]$IdleSeconds = 8, [int]$WaitSeconds = 300)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, WindowsBase
Add-Type @'
using System; using System.Diagnostics; using System.Runtime.InteropServices; using System.Text; using System.Threading;
public static class PinClicks {
  [StructLayout(LayoutKind.Sequential)] public struct Point { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] struct Last { public uint Size, Time; }
  [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point p);
  [DllImport("user32.dll")] static extern void mouse_event(uint flags, int x, int y, int data, IntPtr extra);
  [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(Point p);
  [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr w, uint f);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr w, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string t);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr w, uint m, IntPtr a, IntPtr b);
  [DllImport("user32.dll")] static extern bool GetLastInputInfo(ref Last l);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("winmm.dll")] static extern uint timeBeginPeriod(uint ms);
  public static double Idle() { var l = new Last { Size = 8 }; GetLastInputInfo(ref l); return (uint)(Environment.TickCount - l.Time) / 1000.0; }
  [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);
  // Windows' own way to the taskbar's buttons, which brings it up from under a window that covers the edge.
  public static void WinT() { keybd_event(0x5B, 0, 0, IntPtr.Zero); keybd_event(0x54, 0, 0, IntPtr.Zero); keybd_event(0x54, 0, 2, IntPtr.Zero); keybd_event(0x5B, 0, 2, IntPtr.Zero); }
  static bool OnBar(Point p) { var s = new StringBuilder(64); GetClassName(GetAncestor(WindowFromPoint(p), 2), s, 64); return s.ToString() == "Shell_TrayWnd"; }
  static bool Click(int x, int y) {
    SetCursorPos(x, y); Thread.Sleep(6);
    Point p; GetCursorPos(out p);
    if (Math.Abs(p.X - x) > 2 || Math.Abs(p.Y - y) > 2) throw new Exception("someone else moved the mouse");
    if (!OnBar(p)) return false;
    mouse_event(2, 0, 0, 0, IntPtr.Zero); Thread.Sleep(28); mouse_event(4, 0, 0, 0, IntPtr.Zero);
    return true;
  }
  // Clicks the first, and the second so many milliseconds after the panel has said it is open (0: not at all).
  public static string Try(IntPtr panel, int x1, int y1, int x2, int y2, int gap) {
    timeBeginPeriod(1);
    if (!Click(x1, y1)) return "the taskbar was not under the pointer";
    var clock = Stopwatch.StartNew();
    while (SendMessage(panel, 0x8003, IntPtr.Zero, IntPtr.Zero) == IntPtr.Zero) { if (clock.ElapsedMilliseconds > 1500) return "the first did not open"; Thread.Sleep(1); }
    if (gap == 0) return "";
    var open = clock.ElapsedMilliseconds;
    while (clock.ElapsedMilliseconds < open + gap - 34) Thread.Sleep(1);
    if (!Click(x2, y2)) return "the taskbar was not under the pointer";
    return "";
  }
}
'@
[void][PinClicks]::SetThreadDpiAwarenessContext([IntPtr]-4)
$panel = [PinClicks]::FindWindowEx(0, 0, 'TaskbarFolders.Panel', 'TaskbarFolders panel')
if ($panel -eq 0) { 'the panel is not loaded'; exit 4 }
$config = Get-Content (Join-Path $env:LOCALAPPDATA 'TaskbarFolders\config.json') -Raw | ConvertFrom-Json
$ask = { param([int]$question) [PinClicks]::SendMessage($panel, 0x8003, [IntPtr]$question, 0).ToInt64() }

$waited = 0
while ([PinClicks]::Idle() -lt $IdleSeconds) {
    if ($waited++ -ge $WaitSeconds) { 'the computer was never left alone long enough'; exit 4 }
    Start-Sleep 1
}
$home_ = [PinClicks+Point]::new(); [void][PinClicks]::GetCursorPos([ref]$home_)
$wrong = 0
try {
    # An auto-hiding taskbar comes up for a pointer that moves along the edge, and lists its buttons only then.
    Add-Type -AssemblyName System.Windows.Forms
    $screen = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $tray = [PinClicks]::FindWindowEx(0, 0, 'Shell_TrayWnd', $null)
    $bar = [Windows.Automation.AutomationElement]::FromHandle($tray)
    $isUp = { $bar.Current.BoundingRectangle.Top -lt $screen.Bottom - 30 -and $bar.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition).Count -gt 10 }
    # Before every round: with another program in front it goes down again in between.
    $raise = {
        if (& $isUp) { return }
        foreach ($nudge in 0..40) {
            [Windows.Forms.Cursor]::Position = [Drawing.Point]::new($screen.Left + $screen.Width / 2 + $nudge % 2, $screen.Bottom - $(if ($nudge -gt 10) { 20 } else { 1 }))
            if ($nudge -eq 10) { [PinClicks]::WinT() }
            Start-Sleep -Milliseconds 150
            if (& $isUp) { Start-Sleep -Milliseconds 400; return }
        }
        throw 'the taskbar did not come up (is a full-screen program in front?)'
    }
    & $raise
    # Looked for again before every round: any window that opens or closes meanwhile moves the buttons along.
    $find = {
        $all = $bar.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition)
        foreach ($folder in $config.folders) {
            $button = $all | Where-Object { $_.Current.AutomationId -like "*TaskbarFolders.Folder.$($folder.id)*" } | Select-Object -First 1
            if ($button) { $r = $button.Current.BoundingRectangle; [pscustomobject]@{ Items = @($folder.items).Count; X = [int]($r.X + $r.Width / 2); Y = [int]($r.Y + $r.Height / 2) } }
        }
    }
    $pins = @(& $find)
    if ($pins.Count -lt 2 -or $pins[0].Items -eq $pins[1].Items) { "two folders of different sizes are needed on the taskbar ($($pins.Count) found)"; exit 4 }
    # What must go on working: one click stays open, and the same pin again closes.
    foreach ($gap in 0, 20, 40, 60, 80, 110, 150, 400, 900) {
        $good = 0; $said = @()
        foreach ($n in 1..$Times) {
            & $raise
            $pins = @(& $find)
            $a = $pins[$n % 2]
            $trouble = [PinClicks]::Try($panel, $a.X, $a.Y, $a.X, $a.Y, $gap)
            Start-Sleep -Milliseconds 800
            if ($trouble) { $said += $trouble }
            elseif ((& $ask 0) -eq [int]($gap -eq 0)) { $good++ }
            else { $said += if ($gap) { 'it is open' } else { 'it is closed' } }
            [void][PinClicks]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
            Start-Sleep -Milliseconds 350
        }
        if ($good -lt $Times) { $wrong++ }
        $why = if ($said) { " ($(($said | Group-Object | ForEach-Object { "$($_.Name) x$($_.Count)" }) -join ', '))" }
        if ($gap) { "{0,4} ms, the same pin again: {1} of {2} closed{3}" -f $gap, $good, $Times, $why } else { "one click: {0} of {1} stayed open{2}" -f $good, $Times, $why }
    }
    foreach ($gap in $Gaps) {
        $good = 0; $said = @()
        foreach ($n in 1..$Times) {
            & $raise
            $pins = @(& $find)
            $a, $b = if ($n % 2) { $pins[0], $pins[1] } else { $pins[1], $pins[0] }
            $trouble = [PinClicks]::Try($panel, $a.X, $a.Y, $b.X, $b.Y, $gap)
            if ($trouble) { $said += $trouble; continue }
            # In the end: on a busy computer the taskbar can take most of a second to pass a click on.
            $since = [Environment]::TickCount64
            do { Start-Sleep -Milliseconds 150 } until (((& $ask 0) -eq 1 -and (& $ask 6) -eq $b.Items) -or [Environment]::TickCount64 - $since -gt 2500)
            Start-Sleep -Milliseconds 300  # and it stays
            if ((& $ask 0) -eq 1 -and (& $ask 6) -eq $b.Items) { $good++ }
            else { $said += if ((& $ask 0) -eq 1) { 'the first is still open' } else { 'nothing is open' } }
            [void][PinClicks]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
            Start-Sleep -Milliseconds 350
        }
        if ($good -lt $Times) { $wrong++ }
        "{0,4} ms after opening: {1} of {2} switched{3}" -f $gap, $good, $Times, $(if ($said) { " ($(($said | Group-Object | ForEach-Object { "$($_.Name) x$($_.Count)" }) -join ', '))" })
    }
} catch { "stopped: $($_.Exception.InnerException.Message ?? $_.Exception.Message)"; $wrong = -1 }
finally {
    [void][PinClicks]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
    [Windows.Forms.Cursor]::Position = [Drawing.Point]::new($home_.X, $home_.Y)
}
if ($wrong -lt 0) { exit 4 }
exit [int]($wrong -gt 0)
