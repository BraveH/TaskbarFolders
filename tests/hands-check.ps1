# What switch-check.ps1 leaves out, in the running explorer: the taskbar's right-click list on a program in a folder, and a
# file that is held over a folder's pin until the folder opens, and then in it, which it has to be willing to take. Before
# that the Start menu is opened with a folder open, which must not leave the panel in a higher layer than other programs'
# windows: then nothing could be dropped on it any more. It needs a folder with a program in it on the taskbar.
#
#   .\hands-check.ps1
#
# It moves the pointer, clicks that pin, opens the Start menu and closes it, opens the folder with Windows and its number, and
# right-clicks that program, after checking what is under the pointer. The list is closed with Esc and nothing in it is chosen;
# the drag comes from a small window of its own and is always called off, never dropped. It waits until the computer has been left alone for a while, stops at once if the mouse is moved by someone else,
# and puts the pointer back. It takes no pictures.
# Exit code: 0 all of it works; 1 something does not; 4 it could not be run.
param([int]$IdleSeconds = 10, [int]$WaitSeconds = 480)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, WindowsBase, System.Windows.Forms, System.Drawing
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Windows.Forms.Primitives, System.Drawing.Primitives, System.Drawing.Common, System.ComponentModel.Primitives, System.Threading.Thread, System.Collections.Specialized, System.Runtime.InteropServices @'
using System; using System.Runtime.InteropServices; using System.Text; using System.Threading; using System.Windows.Forms;
public static class Hands {
  [StructLayout(LayoutKind.Sequential)] public struct Point { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] struct Last { public uint Size, Time; }
  [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point p);
  [DllImport("user32.dll")] static extern void mouse_event(uint flags, uint x, uint y, uint data, IntPtr extra);
  [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);
  [DllImport("user32.dll")] static extern bool GetLastInputInfo(ref Last last);
  [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(Point p);
  [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr window, int what);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int size);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string name, string title);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr window, ref Point p);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
  [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint which);
  [DllImport("user32.dll")] static extern bool GetWindowBand(IntPtr window, out uint band);
  public static uint Layer(IntPtr window) { uint band; return GetWindowBand(window, out band) ? band : 0; }  // 1: where ordinary windows are
  static Point last;
  public static uint Idle() { var l = new Last { Size = 8 }; GetLastInputInfo(ref l); return ((uint)Environment.TickCount - l.Time) / 1000; }
  static string Name(IntPtr w) { var s = new StringBuilder(80); GetClassName(w, s, 80); return s.ToString(); }
  public static string Under() { Point p; GetCursorPos(out p); return Name(GetAncestor(WindowFromPoint(p), 2)); }
  public static string Front() { return Name(GetForegroundWindow()); }
  public static void Start() { GetCursorPos(out last); }
  public static void Same() { Point p; GetCursorPos(out p); if (Math.Abs(p.X - last.X) > 2 || Math.Abs(p.Y - last.Y) > 2) throw new Exception("someone else moved the mouse, from " + last.X + "," + last.Y + " to " + p.X + "," + p.Y); }
  public static void To(int x, int y) { Same(); SetCursorPos(x, y); GetCursorPos(out last); Thread.Sleep(8); }
  public static void Glide(int x, int y, int steps) { var from = last; for (int i = 1; i <= steps; i++) To(from.X + (x - from.X) * i / steps, from.Y + (y - from.Y) * i / steps); }
  public static void Press(bool right) { Same(); mouse_event(right ? 8u : 2u, 0, 0, 0, IntPtr.Zero); Thread.Sleep(28); mouse_event(right ? 16u : 4u, 0, 0, 0, IntPtr.Zero); }
  public static void Down() { Same(); mouse_event(2, 0, 0, 0, IntPtr.Zero); }
  public static void Up() { mouse_event(4, 0, 0, 0, IntPtr.Zero); }
  public static void Key(byte key) { keybd_event(key, 0, 0, IntPtr.Zero); keybd_event(key, 0, 2, IntPtr.Zero); }
  public static void WinT() { keybd_event(0x5B, 0, 0, IntPtr.Zero); keybd_event(0x54, 0, 0, IntPtr.Zero); keybd_event(0x54, 0, 2, IntPtr.Zero); keybd_event(0x5B, 0, 2, IntPtr.Zero); }

  // Windows+3 as a slow hand presses it, the Windows key held for longer
  public static void WinNumber(int number, int held) {
    keybd_event(0x5B, 0, 0, IntPtr.Zero);
    try { Thread.Sleep(60); var key = (byte)(0x30 + number % 10); keybd_event(key, 0, 0, IntPtr.Zero); Thread.Sleep(40); keybd_event(key, 0, 2, IntPtr.Zero); Thread.Sleep(held); }
    finally { keybd_event(0x5B, 0, 2, IntPtr.Zero); }
  }

  // The window a file is dragged from. A let-go is called off like Esc: nothing is ever dropped.
  public static volatile bool Off, Dragging, Over, Shown;
  public static volatile int Takes;  // what it is dragged over offers to do with it, from DragDropEffects
  static Form form;
  public static void Source(string file, int x, int y) {
    var thread = new Thread(() => {
      SetThreadDpiAwarenessContext(new IntPtr(-4));
      form = new Form { FormBorderStyle = FormBorderStyle.None, StartPosition = FormStartPosition.Manual, Left = x, Top = y, Width = 160, Height = 60, TopMost = true, ShowInTaskbar = false, Text = "hands-check" };
      form.QueryContinueDrag += (s, e) => { if (Off || e.EscapePressed || (e.KeyState & 1) == 0) e.Action = DragAction.Cancel; };
      form.GiveFeedback += (s, e) => Takes = (int)e.Effect;
      form.MouseDown += (s, e) => { Dragging = true; var data = new DataObject(); data.SetFileDropList(new System.Collections.Specialized.StringCollection { file }); form.DoDragDrop(data, DragDropEffects.Link | DragDropEffects.Copy); Dragging = false; Over = true; };
      form.Shown += (s, e) => Shown = true;
      Application.Run(form);
    });
    thread.SetApartmentState(ApartmentState.STA); thread.IsBackground = true; thread.Start();
    for (int i = 0; i < 500 && !Shown; i++) Thread.Sleep(10);
  }
  // Whether the window is what the pointer would be on, at this place.
  public static bool Free(int x, int y) { form.Invoke(new Action(() => { form.TopMost = false; form.Location = new System.Drawing.Point(x, y); form.TopMost = true; })); Thread.Sleep(80); return Name(GetAncestor(WindowFromPoint(new Point { X = x + 80, Y = y + 30 }), 2)).StartsWith("WindowsForms"); }
  public static void NoSource() { if (form != null) form.Invoke(new Action(() => form.Close())); }
}
'@
[void][Hands]::SetThreadDpiAwarenessContext([IntPtr]-4)
$panel = [Hands]::FindWindowEx(0, 0, 'TaskbarFolders.Panel', 'TaskbarFolders panel')
if ($panel -eq 0) { 'the panel is not loaded'; exit 4 }
$file = Join-Path $env:LOCALAPPDATA 'TaskbarFolders\config.json'
$config = Get-Content $file -Raw | ConvertFrom-Json
$before = (Get-FileHash $file).Hash
$ask = { param([int]$question, [int]$extra = 0) [Hands]::SendMessage($panel, 0x8003, [IntPtr]$question, [IntPtr]$extra).ToInt64() }
$until = { param([scriptblock]$what, [int]$most) $clock = [Diagnostics.Stopwatch]::StartNew(); while (-not (& $what)) { if ($clock.ElapsedMilliseconds -gt $most) { return -1 }; [Hands]::Same(); Start-Sleep -Milliseconds 15 }; $clock.ElapsedMilliseconds }

$waited = 0
while ([Hands]::Idle() -lt $IdleSeconds) {
    if ($waited++ -ge $WaitSeconds) { 'the computer was never left alone long enough'; exit 4 }
    Start-Sleep 1
}
$front = [Hands]::GetForegroundWindow()
$home_ = [Hands+Point]::new(); [void][Hands]::GetCursorPos([ref]$home_)
[Hands]::Start()
$wrong = 0; $scrap = $null
$tray = [Hands]::FindWindowEx(0, 0, 'Shell_TrayWnd', $null)
# After the Start menu the taskbar can stay in the layer it has beside that, until some window is clicked: over what is
# full-screen, and without names for its buttons. The Start menu opened and closed once more brings it down.
$lower = {
    foreach ($try in 1..3) {
        if ([Hands]::Front() -eq 'Windows.UI.Core.CoreWindow') { [Hands]::Key(0x1B); Start-Sleep -Milliseconds 1500 }
        if ([Hands]::Layer($tray) -eq 1) { break }
        [Hands]::Key(0x5B); Start-Sleep -Milliseconds 1500
        [Hands]::Key(0x1B); Start-Sleep -Milliseconds 1500
    }
}
try {
    $screen = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bar = [Windows.Automation.AutomationElement]::FromHandle([Hands]::FindWindowEx(0, 0, 'Shell_TrayWnd', $null))
    $isUp = { $bar.Current.BoundingRectangle.Top -lt $screen.Bottom - 30 }
    $raise = {
        foreach ($nudge in 0..40) {
            if (& $isUp) {  # and it stays for as long as the pointer is on it
                [Hands]::To($screen.Left + $screen.Width / 2 + $nudge % 2, $screen.Bottom - 20)
                Start-Sleep -Milliseconds 400
                if (& $isUp) { return }
            }
            [Hands]::To($screen.Left + $screen.Width / 2 + $nudge % 2, $screen.Bottom - $(if ($nudge -gt 10) { 20 } else { 1 }))
            if ($nudge -eq 10 -and -not [Hands]::Dragging) { [Hands]::WinT() }
            Start-Sleep -Milliseconds 150
        }
        throw 'the taskbar did not come up (is a full-screen program in front?)'
    }
    # A folder with a program directly in it, and where its pin is now.
    $find = {
        $all = $bar.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition)
        foreach ($folder in $config.folders) {
            $index = 0..99 | Where-Object { $_ -lt @($folder.items).Count -and "$(@($folder.items)[$_].target)" -match '\.(exe|lnk)$|^shell:AppsFolder' } | Select-Object -First 1
            if ($folder.live -or $null -eq $index) { continue }
            $button = $all | Where-Object { $_.Current.AutomationId -like "*TaskbarFolders.Folder.$($folder.id)*" } | Select-Object -First 1
            if ($button) { $r = $button.Current.BoundingRectangle; return [pscustomobject]@{ Index = $index; X = [int]($r.X + $r.Width / 2); Y = [int]($r.Y + $r.Height / 2) } }
        }
    }
    $cell = { param([int]$index) $at = & $ask 8 $index; $p = [Hands+Point]::new(); $p.X = [int16]($at -band 0xFFFF); $p.Y = [int16](($at -shr 16) -band 0xFFFF); [void][Hands]::ClientToScreen($panel, [ref]$p); $p }

    & $raise
    $pin = & $find
    if (-not $pin) { 'no folder with a program in it is on the taskbar'; exit 4 }

    # The Start menu, with the folder open
    [Hands]::To($pin.X, $pin.Y)
    if ([Hands]::Under() -ne 'Shell_TrayWnd') { throw "the taskbar was not under the pointer, but $([Hands]::Under())" }
    [Hands]::Press($false)
    if ((& $until { (& $ask 0) -eq 1 } 5000) -lt 0) { throw 'the folder did not open' }
    Start-Sleep -Milliseconds 300  # soon: until 0.7 s after opening the panel takes the keyboard back from the taskbar
    $own = [Hands]::GetWindow($panel, 4) -eq 0
    [Hands]::Key(0x5B)
    if ((& $until { [Hands]::Front() -eq 'Windows.UI.Core.CoreWindow' } 3000) -lt 0) { throw 'the Start menu did not open' }
    Start-Sleep -Milliseconds 900
    [Hands]::Key(0x1B)
    [void](& $until { [Hands]::Front() -ne 'Windows.UI.Core.CoreWindow' } 2000)
    Start-Sleep -Milliseconds 700
    $layer = [Hands]::Layer($panel)
    "Start menu: the panel was $(if ($own) { 'nobody''s' } else { 'OWNED by another window' }), and is in layer $layer afterwards$(if ($layer -ne 1) { ', NOT 1' })"
    if (-not $own -or $layer -ne 1) { $wrong++ }
    [void][Hands]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)

    # Windows+3 or what the pin's number is, which opens it with the Windows key still down
    Start-Sleep -Milliseconds 500
    & $lower; & $raise; $pin = & $find
    $buttons = @($bar.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object { $_.Current.ClassName -like '*TaskListButton*' } | Sort-Object { $_.Current.BoundingRectangle.X })
    $number = 1 + [array]::FindIndex([object[]]$buttons, [Predicate[object]] { param($button) $r = $button.Current.BoundingRectangle; $pin.X -ge $r.X -and $pin.X -lt $r.X + $r.Width })
    # Only among folders: counted wrong, it would start some other program.
    if ($number -lt 1 -or $number -gt 10 -or @($buttons[0..($number - 1)] | Where-Object { $_.Current.AutomationId -notlike '*TaskbarFolders.Folder*' })) { 'Windows+number: not looked at, there are other programs before the pin' }
    else {
        [Hands]::WinNumber($number, 900)
        Start-Sleep -Milliseconds 600
        $open = (& $ask 0) -eq 1
        "Windows+$($number % 10): the folder $(if ($open) { 'opened and stayed' } else { 'is NOT open' }) with the Windows key held for 0.9 s"
        if (-not $open) { $wrong++ }
        [void][Hands]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
        Start-Sleep -Milliseconds 400
    }

    # The list
    foreach ($round in 1..3) {
        & $raise; $pin = & $find
        [Hands]::To($pin.X, $pin.Y)
        if ([Hands]::Under() -ne 'Shell_TrayWnd') { throw "the taskbar was not under the pointer, but $([Hands]::Under()); it was at $($bar.Current.BoundingRectangle), the pin at $($pin.X),$($pin.Y)" }
        [Hands]::Press($false)
        if ((& $until { (& $ask 0) -eq 1 } 5000) -lt 0) { throw 'the folder did not open' }
        [void](& $until { (& $ask 16) -eq 0 } 1500)
        Start-Sleep -Milliseconds 400
        $p = & $cell $pin.Index
        [Hands]::Glide($p.X, $p.Y, 12)
        if ([Hands]::Under() -ne 'TaskbarFolders.Panel') { throw "the panel was not under the pointer, but $([Hands]::Under())" }
        [Hands]::Press($true)
        $took = & $until { [Hands]::Front() -eq 'Windows.UI.Core.CoreWindow' } 3000
        Start-Sleep -Milliseconds 700
        $kept = (& $ask 0) -eq 1 -and (& $ask 11) -ne 0
        if ([Hands]::Front() -eq 'Windows.UI.Core.CoreWindow') { [Hands]::Key(0x1B) }
        $gone = & $until { (& $ask 11) -eq 0 } 2000
        $stays = (& $ask 0) -eq 1
        [void][Hands]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
        $good = $took -ge 0 -and $kept -and $gone -ge 0 -and $stays
        "right-click: the list was there after $took ms, the folder $(if ($kept) { 'stayed behind it' } else { 'was GONE' }); Esc $(if ($gone -ge 0 -and $stays) { 'closed the list only' } else { 'did NOT close just the list' })"
        if (-not $good) { $wrong++ }
        Start-Sleep -Milliseconds 500
    }

    # A taskbar that hides itself stays for as long as the folder is open, with the pointer in the folder. On every screen.
    # And who has the keyboard once the folder is closed with Esc, which is said, not judged: on Windows 10 the program that had it
    # before the click on the pin, on Windows 11 (22631) the taskbar, which then stays up until something else is clicked.
    $first = $bar, $screen
    foreach ($type in 'Shell_TrayWnd', 'Shell_SecondaryTrayWnd') {
        $window = [Hands]::FindWindowEx(0, 0, $type, $null)
        if ($window -eq 0) { continue }
        $bar = [Windows.Automation.AutomationElement]::FromHandle($window)
        $screen = [Windows.Forms.Screen]::FromHandle($window).Bounds
        [void][Hands]::SetForegroundWindow($front)
        & $raise; $pin = & $find
        if (-not $pin) { "$type`: no such folder on it, not looked at"; continue }
        $had = [Hands]::GetForegroundWindow()
        $usual = [Hands]::Front() -notin 'Shell_TrayWnd', 'Shell_SecondaryTrayWnd'  # it may have had to be brought up with Windows+T
        [Hands]::To($pin.X, $pin.Y)
        if ([Hands]::Under() -ne $type) { throw "$type was not under the pointer, but $([Hands]::Under())" }
        [Hands]::Press($false)
        if ((& $until { (& $ask 0) -eq 1 } 5000) -lt 0) { throw 'the folder did not open' }
        Start-Sleep -Milliseconds 400
        $p = & $cell $pin.Index
        [Hands]::Glide($p.X, $p.Y, 12)
        $in = [Hands]::Under()
        $up = foreach ($second in 1..5) { Start-Sleep 1; [Hands]::To($p.X + $second % 2, $p.Y); & $isUp }
        $open = (& $ask 0) -eq 1
        [void][Hands]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
        [Hands]::Glide($screen.Left + $screen.Width / 2, $screen.Top + $screen.Height / 2, 10)
        Start-Sleep -Milliseconds 2500
        $back = if (-not $usual) { 'not looked at' } elseif ([Hands]::GetForegroundWindow() -eq $had) { 'back where it was' } else { "with $([Hands]::Front())" }
        $good = $open -and $in -eq 'TaskbarFolders.Panel' -and $up -notcontains $false
        "$type`: $(@($up -eq $true).Count) of 5 s up with the pointer in the folder$(if (-not $good) { " (NOT as it should be: open $open, under the pointer $in)" }); after closing it is $(if (& $isUp) { 'still up' } else { 'hidden' }), the keyboard $back"
        if (-not $good) { $wrong++ }
    }
    $bar, $screen = $first
    & $raise; $pin = & $find

    # The drag
    $scrap = Join-Path ([IO.Path]::GetTempPath()) 'hands-check.txt'
    Set-Content $scrap 'nothing'
    [Hands]::Source($scrap, $screen.Left + 300, $screen.Top + 300)
    $place = foreach ($y in 300, 60, 600, 800) { foreach ($x in 300, 60, 900, 1500) { if ([Hands]::Free($screen.Left + $x, $screen.Top + $y)) { [pscustomobject]@{ X = $screen.Left + $x; Y = $screen.Top + $y } } } }
    $place = @($place)[0]
    if (-not $place) { throw 'there is no free place for the window to drag from' }
    [void][Hands]::Free($place.X, $place.Y)
    [Hands]::Glide($place.X + 80, $place.Y + 30, 10)
    if ([Hands]::Under() -notlike 'WindowsForms*') { throw "the window to drag from was not under the pointer, but $([Hands]::Under())" }
    [Hands]::Down()
    if ((& $until { [Hands]::Dragging } 1500) -lt 0) { throw 'the drag did not start' }
    [Hands]::Glide($place.X + 100, $place.Y + 60, 10)
    [Hands]::Glide($pin.X, $screen.Bottom - 1, 40)
    & $raise
    $pin = & $find
    [Hands]::Glide($pin.X, $pin.Y, 10)
    $clock = [Diagnostics.Stopwatch]::StartNew()
    # Held, with the small movements of a hand
    while ((& $ask 0) -ne 1 -and $clock.ElapsedMilliseconds -lt 4000) { [Hands]::To($pin.X + ($clock.ElapsedMilliseconds / 100) % 2, $pin.Y); Start-Sleep -Milliseconds 40 }
    $opened = if ((& $ask 0) -eq 1) { $clock.ElapsedMilliseconds } else { -1 }
    $in = $false; $takes = 0; $under = ''
    if ($opened -ge 0) {
        Start-Sleep -Milliseconds 500
        $p = & $cell $pin.Index
        [Hands]::Glide($p.X - 38, $p.Y, 15)
        # Longer than a folder stays open for what has gone elsewhere
        foreach ($move in 1..30) { [Hands]::To($p.X - 38 + $move % 2, $p.Y); Start-Sleep -Milliseconds 100 }
        $under = [Hands]::Under()
        $takes = [Hands]::Takes -band 7
        $in = (& $ask 0) -eq 1
    }
    [Hands]::Off = $true
    [void](& $until { [Hands]::Over } 1500)
    [Hands]::Up()
    $closed = & $until { (& $ask 0) -eq 0 } 3000
    "drag: the folder opened after $opened ms, and $(if ($in) { 'stayed' } else { 'did NOT stay' }) while the file was held in it, $(if ($takes) { 'and would take it' } else { "but would NOT take it (under the pointer: $under)" }); called off, it $(if ($closed -ge 0) { 'closed' } else { 'did NOT close' })"
    if ($opened -lt 0 -or -not $in -or -not $takes -or $closed -lt 0) { $wrong++ }
} catch { "stopped: $($_.Exception.InnerException.Message ?? $_.Exception.Message)"; $wrong = -1 }
finally {
    [Hands]::Off = $true
    if ([Hands]::Dragging) { Start-Sleep -Milliseconds 300; [Hands]::Up() }
    [void][Hands]::SendMessage($panel, 0x100, [IntPtr]0x1B, 0)
    [Hands]::NoSource()
    & $lower
    if ([Hands]::Layer($tray) -ne 1) { 'the taskbar was LEFT above other windows: open the Start menu once' }
    if ($front -ne 0) { [void][Hands]::SetForegroundWindow($front) }
    if ($scrap) { Remove-Item $scrap -ErrorAction SilentlyContinue }
    if ($wrong -ge 0) { [Windows.Forms.Cursor]::Position = [Drawing.Point]::new($home_.X, $home_.Y) }
}
"the folders are $(if ((Get-FileHash $file).Hash -eq $before) { 'as they were' } else { 'NOT as they were' })"
if ($wrong -lt 0) { exit 4 }
exit [int]($wrong -gt 0)
