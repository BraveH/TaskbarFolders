# Exercises the panel inside the running explorer with real mouse and key input, on each taskbar.
# It moves the pointer, but only ever clicks the folder pin under test, the panel itself, or bare
# taskbar (and a window it makes itself), after checking what is under the pointer. It never closes,
# minimises or moves a window it did not open: a full-screen window that keeps a taskbar hidden makes that bar "not run".
#
#   .\live-check.ps1 -Step hover                 is each taskbar able to come up at all
#   .\live-check.ps1 -Step cold                  with nothing loaded: a click on the pin loads and opens
#   .\live-check.ps1 -Step click                 open, stay shown, into a folder, back, close, toggle
#   .\live-check.ps1 -Step launch -Items a,b     click the named items of the subfolder -Into
#   .\live-check.ps1 -Step scroll -Into name     wheel and thumb on a long folder
#   .\live-check.ps1 -Step list -Into name -Items a,b   the taskbar's right-click list on each item
#   .\live-check.ps1 -Step menu -Into name       Shift+right-click menu: show, open file location, edit
#   .\live-check.ps1 -Step measure -Cycles 200   explorer's handles and memory around many opens
#
# Exit code: 0 all that was asked passed; 1 something failed; 4 something could not be run.
param(
    [Parameter(Mandatory)][ValidateSet('hover', 'cold', 'click', 'launch', 'scroll', 'list', 'menu', 'measure')][string]$Step,
    [string]$PinAppId = 'TaskbarFolders.SpikeTest',
    [ValidateSet('Both', 'Primary', 'Secondary')][string]$Bar = 'Both',
    [string]$ShotDirectory = $env:TEMP,
    [string]$Data = (Join-Path $env:LOCALAPPDATA 'TaskbarFolders'),
    [string]$Into,
    [string[]]$Items = @(),
    [hashtable]$ExpectFront = @{},  # item name -> what the window then in front must match: "title class (process)"
    [int]$Cycles = 200,
    [int]$WaitForBarSeconds = 180
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms, WindowsBase
Add-Type -Namespace Live -Name Win -MemberDefinition @'
[DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
[DllImport("user32.dll")] public static extern bool IsIconic(IntPtr window);
[DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr window);
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern IntPtr GetTopWindow(IntPtr parent);
[DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint command);
[DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr window, int flags);
[DllImport("user32.dll", EntryPoint="GetWindowLongPtrW")] public static extern IntPtr GetLong(IntPtr window, int index);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr window, System.Text.StringBuilder name, int max);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr window, System.Text.StringBuilder name, int max);
[DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr window, int attribute, out int value, int size);
[DllImport("shell32.dll")] public static extern int SHQueryUserNotificationState(out int state);
[StructLayout(LayoutKind.Sequential)] public struct Rect { public int L, T, R, B; }
[StructLayout(LayoutKind.Sequential)] public struct Point { public int X, Y; }
[StructLayout(LayoutKind.Sequential)] public struct Info { public int Size; public Rect Monitor; public Rect Work; public int Flags; }
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
[DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr window, ref Point point);
[DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point point);
[DllImport("user32.dll")] public static extern IntPtr MonitorFromWindow(IntPtr window, int flags);
[DllImport("user32.dll")] public static extern bool GetMonitorInfo(IntPtr monitor, ref Info info);
[DllImport("shcore.dll")] public static extern int GetDpiForMonitor(IntPtr monitor, int type, out uint x, out uint y);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool GetCursorPos(out Point point);
[DllImport("user32.dll")] public static extern void mouse_event(int flags, int dx, int dy, int data, IntPtr extra);
[DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, int flags, IntPtr extra);
[DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr wParam, IntPtr lParam, uint flags, uint timeout, out IntPtr result);
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
[DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr process, uint flags);
[StructLayout(LayoutKind.Sequential)] public struct LastInput { public uint Size; public uint Time; }
[DllImport("user32.dll")] static extern bool GetLastInputInfo(ref LastInput info);
public static uint IdleMilliseconds() { var i = new LastInput { Size = 8 }; GetLastInputInfo(ref i); return unchecked((uint)Environment.TickCount - i.Time); }
[StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct OpenRequest { public int X, Y; [MarshalAs(UnmanagedType.ByValTStr, SizeConst=96)] public string AppId; }
[StructLayout(LayoutKind.Sequential)] struct CopyData { public IntPtr Id; public int Size; public IntPtr Data; }
[DllImport("user32.dll", EntryPoint="SendMessageTimeoutW")] static extern IntPtr SendCopy(IntPtr window, uint message, IntPtr wParam, ref CopyData data, uint flags, uint timeout, out IntPtr result);
[DllImport("user32.dll")] static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
[DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr window);
[DllImport("user32.dll")] static extern int ReleaseDC(IntPtr window, IntPtr dc);
[DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
[DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int width, int height);
[DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr dc, IntPtr item);
[DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr item);
[DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr dc);
[StructLayout(LayoutKind.Sequential)] struct Header { public int Size, Width, Height; public short Planes, Bits; public int Compression, ImageSize, X, Y, Used, Important; }
[DllImport("gdi32.dll")] static extern int GetDIBits(IntPtr dc, IntPtr bitmap, uint start, uint lines, byte[] bits, ref Header info, uint usage);
// How many pixels of what the window shows are as bright as text and icons; -1 without a picture.
public static int Clear(IntPtr window) {
    Rect r; GetWindowRect(window, out r);
    int width = r.R - r.L, height = r.B - r.T;
    if (width <= 0 || height <= 0) return -1;
    IntPtr screen = GetDC(IntPtr.Zero), memory = CreateCompatibleDC(screen), bitmap = CreateCompatibleBitmap(screen, width, height);
    IntPtr before = SelectObject(memory, bitmap);
    bool drawn = PrintWindow(window, memory, 2);
    SelectObject(memory, before);
    var header = new Header { Size = 40, Width = width, Height = -height, Planes = 1, Bits = 32 };
    var pixels = new byte[width * height * 4];
    GetDIBits(screen, bitmap, 0, (uint)height, pixels, ref header, 0);
    DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(IntPtr.Zero, screen);
    if (!drawn) return -1;
    int clear = 0;
    for (int at = 0; at < pixels.Length; at += 4)
        if ((pixels[at + 2] * 3 + pixels[at + 1] * 6 + pixels[at]) / 10 > 100) clear++;
    return clear;
}
public static bool Open(IntPtr panel, int x, int y, string appId) {
    var request = new OpenRequest { X = x, Y = y, AppId = appId };
    var bytes = Marshal.SizeOf(request);
    var memory = Marshal.AllocHGlobal(bytes);
    try {
        Marshal.StructureToPtr(request, memory, false);
        var data = new CopyData { Id = (IntPtr)0x54424601, Size = bytes, Data = memory };
        IntPtr accepted;
        return SendCopy(panel, 0x4A, IntPtr.Zero, ref data, 2, 5000, out accepted) != IntPtr.Zero && accepted != IntPtr.Zero;
    } finally { Marshal.FreeHGlobal(memory); }
}
'@
[void][Live.Win]::SetThreadDpiAwarenessContext([IntPtr](-4))
$none = [NullString]::Value
$script:failed = 0
$script:notRun = 0
function Pass([string]$text) { "  pass     $text" }
function Fail([string]$text) { $script:failed++; "  FAIL     $text" }
function Skip([string]$text) { $script:notRun++; "  NOT RUN  $text" }
function Check([bool]$ok, [string]$text) { if ($ok) { Pass $text } else { Fail $text } }

function Get-Name([IntPtr]$window) {
    $class = New-Object Text.StringBuilder 200
    [void][Live.Win]::GetClassName($window, $class, 200)
    $id = [uint32]0
    [void][Live.Win]::GetWindowThreadProcessId($window, [ref]$id)
    "$class ($((Get-Process -Id $id -ErrorAction SilentlyContinue).ProcessName))"
}

function Get-Front {
    $window = [Live.Win]::GetForegroundWindow()
    $title = New-Object Text.StringBuilder 300
    [void][Live.Win]::GetWindowText($window, $title, 300)
    "$title $(Get-Name $window)"
}

# Waits for the window in front to match: a program started through a middle process can open behind
# everything if the right to take the foreground got lost on the way.
function Test-Front([string]$pattern, [string]$what) {
    for ($i = 0; $i -lt 40 -and (Get-Front) -notmatch $pattern; $i++) { Start-Sleep -Milliseconds 250 }
    Check ((Get-Front) -match $pattern) "$what comes to the front ($(Get-Front))"
}

function Get-Rect([IntPtr]$window) { $r = New-Object Live.Win+Rect; [void][Live.Win]::GetWindowRect($window, [ref]$r); $r }

function Get-Bars {
    foreach ($pair in @(@('Primary', 'Shell_TrayWnd'), @('Secondary', 'Shell_SecondaryTrayWnd'))) {
        if ($Bar -ne 'Both' -and $Bar -ne $pair[0]) { continue }
        $window = [Live.Win]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, $pair[1], $none)
        if ($window -eq [IntPtr]::Zero) { continue }
        $monitor = [Live.Win]::MonitorFromWindow($window, 2)
        $info = New-Object Live.Win+Info; $info.Size = 40
        [void][Live.Win]::GetMonitorInfo($monitor, [ref]$info)
        $dpi = [uint32]96; $dpiY = [uint32]96
        [void][Live.Win]::GetDpiForMonitor($monitor, 0, [ref]$dpi, [ref]$dpiY)
        [pscustomobject]@{ Name = $pair[0]; Window = $window; Monitor = $info.Monitor; Scale = $dpi / 96.0 }
    }
}

# Windows that cover a whole monitor without being a maximised, captioned window or part of the shell.
# Information only: whether the taskbar really comes up is decided by trying.
function Get-Covering($taskbar) {
    $m = $taskbar.Monitor
    $window = [Live.Win]::GetTopWindow([IntPtr]::Zero)
    while ($window -ne [IntPtr]::Zero) {
        if ([Live.Win]::IsWindowVisible($window) -and -not [Live.Win]::IsIconic($window)) {
            $cloaked = 0
            [void][Live.Win]::DwmGetWindowAttribute($window, 14, [ref]$cloaked, 4)
            $r = Get-Rect $window
            $style = [Live.Win]::GetLong($window, -16).ToInt64()
            $exStyle = [Live.Win]::GetLong($window, -20).ToInt64()
            $captioned = [Live.Win]::IsZoomed($window) -and ($style -band 0x00C00000) -eq 0x00C00000
            if (-not $cloaked -and -not $captioned -and -not ($exStyle -band 0x20) -and
                $r.L -le $m.L -and $r.T -le $m.T -and $r.R -ge $m.R -and $r.B -ge $m.B) {
                $name = Get-Name $window
                if ($name -notmatch '^(Progman|WorkerW|Shell_TrayWnd|Shell_SecondaryTrayWnd|TaskbarFolders)') { return $name }
            }
        }
        $window = [Live.Win]::GetWindow($window, 2)
    }
    $null
}

function Get-Raised($taskbar) {
    $r = Get-Rect $taskbar.Window
    [math]::Min($r.B, $taskbar.Monitor.B) - [math]::Max($r.T, $taskbar.Monitor.T)
}

function Wait-Quiet([int]$Seconds = 2) {
    for ($i = 0; $i -lt 1200 -and [Live.Win]::IdleMilliseconds() -lt $Seconds * 1000; $i++) { Start-Sleep -Milliseconds 250 }
    [Live.Win]::IdleMilliseconds() -ge $Seconds * 1000
}

function Move-Jiggle([int]$i) { [Live.Win]::mouse_event(1, $(if ($i % 2) { 1 } else { -1 }), 0, 0, [IntPtr]::Zero) }

# Pushes against the bottom edge until the whole taskbar is up.
function Show-Bar($taskbar, [int]$x) {
    $m = $taskbar.Monitor
    [void][Live.Win]::SetCursorPos($x, $m.B - [int](500 * $taskbar.Scale)); Start-Sleep -Milliseconds 400
    [void][Live.Win]::SetCursorPos($x, $m.B - 1)
    for ($i = 0; $i -lt 30; $i++) {
        Start-Sleep -Milliseconds 100
        Move-Jiggle $i
        if ((Get-Raised $taskbar) -ge 46 * $taskbar.Scale) {
            # It can slide up underneath a full-screen window: it has to be what is actually there.
            $p = New-Object Live.Win+Point; $p.X = $x; $p.Y = $m.B - [int](10 * $taskbar.Scale)
            if ([Live.Win]::GetAncestor([Live.Win]::WindowFromPoint($p), 2) -eq $taskbar.Window) { return $true }
        }
    }
    $false
}

function Wait-Bar($taskbar) {
    $deadline = (Get-Date).AddSeconds($WaitForBarSeconds)
    $x = [int](($taskbar.Monitor.L + $taskbar.Monitor.R) / 2)
    do {
        if ((Wait-Quiet) -and (Show-Bar $taskbar $x)) { return $true }
        Start-Sleep -Seconds 5
    } while ((Get-Date) -lt $deadline)
    $state = 0; [void][Live.Win]::SHQueryUserNotificationState([ref]$state)
    $script:blocker = "the taskbar would not come up in $WaitForBarSeconds s (full-screen window: $(Get-Covering $taskbar); foreground: $(Get-Name ([Live.Win]::GetForegroundWindow())); notification state $state)"
    $false
}

# ---- explorer, the panel ---------------------------------------------------------------------

function Get-ExplorerId {
    $tray = [Live.Win]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, 'Shell_TrayWnd', $none)
    $id = [uint32]0
    [void][Live.Win]::GetWindowThreadProcessId($tray, [ref]$id)
    $id
}

# By explorer's process: a test host running elsewhere has a window of the same class.
function Get-Panel {
    $explorer = Get-ExplorerId
    $window = [IntPtr]::Zero
    while (($window = [Live.Win]::FindWindowEx([IntPtr]::Zero, $window, 'TaskbarFolders.Panel', 'TaskbarFolders panel')) -ne [IntPtr]::Zero) {
        $id = [uint32]0
        [void][Live.Win]::GetWindowThreadProcessId($window, [ref]$id)
        if ($id -eq $explorer) { return $window }
    }
    [IntPtr]::Zero
}

$questions = @{ Open = 0; Depth = 1; Scroll = 2; MaxScroll = 3; Paints = 4; Thumb = 5; Items = 6; Selected = 7; Cell = 8; Back = 9; List = 11 }
# The panel is part of the taskbar: while it shows, the taskbar does not hide, wherever the pointer is.
function Test-Stays([string]$when) {
    $m = $taskbar.Monitor
    [void][Live.Win]::SetCursorPos($m.L + [int](($m.R - $m.L) * 0.1), $m.T + [int](($m.B - $m.T) * 0.25)); Move-Jiggle 0
    Start-Sleep -Seconds 3
    Check ((Get-Raised $taskbar) -ge 46 * $taskbar.Scale -and (Ask Open) -eq 1) "the taskbar stays up $when ($(Get-Raised $taskbar) px)"
}

# Closed, the panel lets the taskbar go: with the keyboard in a window of this script's own and the
# pointer away, it hides. (Right after Esc the taskbar itself has the keyboard, and then stays up in
# stock Windows too.)
function Test-Hides {
    $m = $taskbar.Monitor
    $own = New-Object System.Windows.Forms.Form
    $own.Text = 'Taskbar Folders check'; $own.TopMost = $true; $own.ShowInTaskbar = $false
    $own.StartPosition = 'Manual'
    $own.Location = New-Object System.Drawing.Point ($m.L + 60), ($m.T + 60)
    $own.Size = New-Object System.Drawing.Size 360, 240
    try {
        $own.Show(); [System.Windows.Forms.Application]::DoEvents()
        $p = New-Object Live.Win+Point; $p.X = $own.Left + 180; $p.Y = $own.Top + 140
        [void][Live.Win]::SetCursorPos($p.X, $p.Y)
        if ([Live.Win]::GetAncestor([Live.Win]::WindowFromPoint($p), 2) -ne $own.Handle) {
            Skip 'the taskbar hides again once closed: something covers the window made for it'
            return
        }
        Send-Click
        for ($i = 0; $i -lt 30; $i++) { Start-Sleep -Milliseconds 100; [System.Windows.Forms.Application]::DoEvents() }
        Check ((Get-Raised $taskbar) -lt 46 * $taskbar.Scale) "and, closed, the taskbar hides again ($(Get-Raised $taskbar) px)"
    } finally { $own.Close(); $own.Dispose() }
}

function Ask([string]$what, [int]$extra = 0) {
    $result = [IntPtr]::Zero
    $sent = [Live.Win]::SendMessageTimeout($script:panel, 0x8003, [IntPtr]$questions[$what], [IntPtr]$extra, 2, 3000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero) { throw "the panel did not answer $what" }
    $result.ToInt64()
}

function Get-ScreenPoint([long]$packed) {
    $p = New-Object Live.Win+Point
    $p.X = [int][int16]($packed -band 0xFFFF)
    $p.Y = [int][int16](($packed -shr 16) -band 0xFFFF)
    [void][Live.Win]::ClientToScreen($script:panel, [ref]$p)
    $p
}

function Get-Pin($taskbar) {
    $bridge = [Live.Win]::FindWindowEx($taskbar.Window, [IntPtr]::Zero, 'Windows.UI.Composition.DesktopWindowContentBridge', $none)
    $condition = New-Object System.Windows.Automation.PropertyCondition ([System.Windows.Automation.AutomationElement]::AutomationIdProperty), "Appid: $PinAppId"
    for ($i = 0; $i -lt 10; $i++) {
        $pin = [System.Windows.Automation.AutomationElement]::FromHandle($bridge).FindFirst([System.Windows.Automation.TreeScope]::Descendants, $condition)
        if ($pin) { return $pin.Current.BoundingRectangle }
        Start-Sleep -Milliseconds 400
    }
    $null
}

# A point of the taskbar with no button on it: the middle of the widest gap between everything UI
# Automation reports there. (A fixed spot is not safe: on a centred taskbar it can be Start.)
function Get-BarePoint($taskbar) {
    $bridge = [Live.Win]::FindWindowEx($taskbar.Window, [IntPtr]::Zero, 'Windows.UI.Composition.DesktopWindowContentBridge', $none)
    $m = $taskbar.Monitor
    $taken = @([System.Windows.Automation.AutomationElement]::FromHandle($bridge).FindAll(
            [System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition) |
        ForEach-Object { $_.Current.BoundingRectangle } |
        Where-Object { -not $_.IsEmpty -and $_.Width -gt 0 -and $_.Width -lt ($m.R - $m.L) * 0.4 } |
        Sort-Object X)
    if (-not $taken) { return $null }  # cannot read it: do not click blind
    $best = 0; $at = $null; $from = $m.L
    foreach ($r in $taken + @([System.Windows.Rect]::new($m.R, 0, 0, 0))) {
        if ($r.X - $from -gt $best) { $best = $r.X - $from; $at = ($from + $r.X) / 2 }
        $from = [math]::Max($from, $r.X + $r.Width)
    }
    if ($best -lt 60 * $taskbar.Scale) { return $null }
    $p = New-Object Live.Win+Point
    $p.X = [int]$at
    $p.Y = [int]($m.B - 20 * $taskbar.Scale)
    $p
}

# Leaves the pointer on the pin, or says why not. Never leaves it "nearly" there.
function Move-ToPin($taskbar) {
    for ($attempt = 1; $attempt -le 4; $attempt++) {
        if (-not (Wait-Bar $taskbar)) { return $false }
        $rect = Get-Pin $taskbar
        if (-not $rect) { $script:blocker = "no pin with the identity $PinAppId on this taskbar"; return $false }
        $x = [int]($rect.X + $rect.Width / 2)
        $y = [int]($taskbar.Monitor.B - $rect.Height / 2)
        [void](Show-Bar $taskbar ($x - [int](60 * $taskbar.Scale)))
        [void][Live.Win]::SetCursorPos($x - [int](24 * $taskbar.Scale), $y)
        for ($i = 0; $i -lt 8; $i++) {
            [void][Live.Win]::SetCursorPos($x - [int](24 * $taskbar.Scale * (7 - $i) / 7), $y); Move-Jiggle $i
            Start-Sleep -Milliseconds 30
        }
        Start-Sleep -Milliseconds 300
        $p = New-Object Live.Win+Point; [void][Live.Win]::GetCursorPos([ref]$p)
        $now = Get-Pin $taskbar
        $onPin = $now -and $p.X -gt $now.X + 3 -and $p.X -lt $now.X + $now.Width - 3 -and $p.Y -gt $now.Y -and
            $p.Y -lt $now.Y + $now.Height -and $now.Y -lt $taskbar.Monitor.B - 8
        $under = [Live.Win]::GetAncestor([Live.Win]::WindowFromPoint($p), 2)
        if ($onPin -and $under -eq $taskbar.Window) { $script:aim = $p; return $true }
        $script:blocker = "could not put the pointer on the pin (at $($p.X),$($p.Y); under it: $(Get-Name $under))"
        Start-Sleep -Seconds 1
    }
    $false
}

function Send-Click {
    [Live.Win]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 80
    [Live.Win]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
}

# Clicks where Move-ToPin left the pointer, and only if it is still there.
function Click-Pin {
    $p = New-Object Live.Win+Point; [void][Live.Win]::GetCursorPos([ref]$p)
    if ([math]::Abs($p.X - $script:aim.X) -gt 6 -or [math]::Abs($p.Y - $script:aim.Y) -gt 6) { return $false }
    Send-Click
    $true
}

# Clicks a point of the panel, only if the panel is what is there.
function Click-Panel($point) {
    [void][Live.Win]::SetCursorPos($point.X, $point.Y); Start-Sleep -Milliseconds 80; Move-Jiggle 0; Start-Sleep -Milliseconds 120
    $p = New-Object Live.Win+Point; [void][Live.Win]::GetCursorPos([ref]$p)
    if ([Live.Win]::WindowFromPoint($p) -ne $script:panel) { return $false }
    Send-Click
    $true
}

# The popup menu explorer is showing, if any.
function Get-Menu {
    $explorer = Get-ExplorerId
    $window = [IntPtr]::Zero
    while (($window = [Live.Win]::FindWindowEx([IntPtr]::Zero, $window, '#32768', $none)) -ne [IntPtr]::Zero) {
        $id = [uint32]0
        [void][Live.Win]::GetWindowThreadProcessId($window, [ref]$id)
        if ($id -eq $explorer -and [Live.Win]::IsWindowVisible($window)) { return $window }
    }
    [IntPtr]::Zero
}

# Right-clicks a point of the panel, only if the panel is what is there.
function Click-Right($point) {
    [void][Live.Win]::SetCursorPos($point.X, $point.Y); Start-Sleep -Milliseconds 80; Move-Jiggle 0; Start-Sleep -Milliseconds 120
    if ([Live.Win]::WindowFromPoint($point) -ne $script:panel) { return $false }
    [Live.Win]::mouse_event(8, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 80
    [Live.Win]::mouse_event(16, 0, 0, 0, [IntPtr]::Zero)
    $true
}

# The window of the taskbar's right-click list, while it is in front.
function Get-List {
    $window = [Live.Win]::GetForegroundWindow()
    $class = New-Object Text.StringBuilder 100
    [void][Live.Win]::GetClassName($window, $class, 100)
    if ($class.ToString() -eq 'Windows.UI.Core.CoreWindow') { $window } else { [IntPtr]::Zero }
}

# The list's rows, naming only those any program has: the others can be the user's own documents.
function Get-ListRows([IntPtr]$list, [string]$item) {
    $condition = New-Object System.Windows.Automation.PropertyCondition ([System.Windows.Automation.AutomationElement]::ControlTypeProperty), ([System.Windows.Automation.ControlType]::ListItem)
    $rows = @([System.Windows.Automation.AutomationElement]::FromHandle($list).FindAll([System.Windows.Automation.TreeScope]::Descendants, $condition) | ForEach-Object { $_.Current.Name })
    $commands = '^(Pin to taskbar|Unpin from taskbar|End task|End all tasks|Close window|Close all windows)$'
    $first = 0..$rows.Count | Where-Object { $_ -lt $rows.Count -and $rows[$_] -match $commands } | Select-Object -First 1
    $shown = @()
    if ($first -gt 0) {
        $app = $rows[$first - 1]
        $words = @($item -split '\W+' | Where-Object { $_.Length -gt 2 })
        $shown += if ($words | Where-Object { $app -like "*$_*" }) { "app row '$app'" } else { 'a row above them (name not like the item, not printed)' }
        if ($first -gt 1) { $shown += "$($first - 1) more above" }
    }
    $shown += @($rows | Where-Object { $_ -match $commands })
    $shown -join ' | '
}

# Right-clicks with Shift for the plain menu; returns its entries.
function Open-Menu($point) {
    [Live.Win]::keybd_event(0x10, 0, 0, [IntPtr]::Zero)
    try {
        if (-not (Click-Right $point)) { return }
        Start-Sleep -Milliseconds 700
    } finally { [Live.Win]::keybd_event(0x10, 0, 2, [IntPtr]::Zero) }
    $menu = Get-Menu
    if ($menu -eq [IntPtr]::Zero) { return }
    $condition = New-Object System.Windows.Automation.PropertyCondition ([System.Windows.Automation.AutomationElement]::ControlTypeProperty), ([System.Windows.Automation.ControlType]::MenuItem)
    [System.Windows.Automation.AutomationElement]::FromHandle($menu).FindAll([System.Windows.Automation.TreeScope]::Descendants, $condition) |
        ForEach-Object { [pscustomobject]@{ Name = $_.Current.Name; Rect = $_.Current.BoundingRectangle } }
}

# Clicks a menu entry, only if the menu is what is there.
function Click-Entry($entry) {
    $p = New-Object Live.Win+Point
    $p.X = [int]($entry.Rect.X + $entry.Rect.Width / 2); $p.Y = [int]($entry.Rect.Y + $entry.Rect.Height / 2)
    [void][Live.Win]::SetCursorPos($p.X, $p.Y); Start-Sleep -Milliseconds 80; Move-Jiggle 0; Start-Sleep -Milliseconds 200
    if ([Live.Win]::WindowFromPoint($p) -ne (Get-Menu)) { return $false }
    Send-Click
    $true
}

function Save-Shot($taskbar, [string]$name) {
    $m = $taskbar.Monitor
    $p = Get-Rect $script:panel
    $left = [math]::Max($m.L, $p.L - 40); $right = [math]::Min($m.R, $p.R + 40)
    $top = [math]::Max($m.T, $p.T - 20); $bottom = $m.B
    if ($right -le $left -or $bottom -le $top) { return }
    $bitmap = New-Object System.Drawing.Bitmap ([int]($right - $left)), ([int]($bottom - $top))
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($left, $top, 0, 0, $bitmap.Size)
    $path = Join-Path $ShotDirectory "live-$($taskbar.Name)-$name.png"
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose(); $bitmap.Dispose()
    "           picture: $path"
}

function Get-Folder {
    $config = Get-Content (Join-Path $Data 'config.json') -Raw | ConvertFrom-Json
    $folder = $config.folders | Where-Object { $_.appId -eq $PinAppId -or "TaskbarFolders.Folder.$($_.id)" -eq $PinAppId } | Select-Object -First 1
    if (-not $folder) { throw "config.json has no folder for $PinAppId" }
    $folder
}

# Opens the folder under test by clicking its pin. True once the panel says it is shown.
function Open-ByClick($taskbar) {
    if (-not (Move-ToPin $taskbar)) { return $false }
    if (-not (Click-Pin)) { $script:blocker = 'the mouse was moved'; return $false }
    Start-Sleep -Milliseconds 900
    if ((Ask Open) -ne 1) { $script:blocker = 'a click on the pin did not open the panel'; return $false }
    $true
}

function Close-WithEscape {
    # Esc goes up one level at a time, and closes from the top one.
    for ($level = 0; $level -lt 8 -and (Ask Open) -eq 1; $level++) {
        if ([Live.Win]::GetForegroundWindow() -eq $script:panel) {
            [Live.Win]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero); [Live.Win]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero)
        } else {
            [void][Live.Win]::PostMessage($script:panel, 0x100, [IntPtr]0x1B, [IntPtr]::Zero)
        }
        Start-Sleep -Milliseconds 500
    }
}

# Down the folders named, by clicking them.
function Enter-Folder($folder, [string]$name) {
    $index = [array]::IndexOf(@($folder.items | ForEach-Object name), $name)
    if ($index -lt 0) { throw "there is no '$name' in that folder" }
    $cell = Ask Cell $index
    if ($cell -eq -1) { throw "'$name' is scrolled out of view" }
    if (-not (Click-Panel (Get-ScreenPoint $cell))) { return $null }
    Start-Sleep -Milliseconds 600
    $folder.items[$index]
}

# ---- the steps -------------------------------------------------------------------------------

$home0 = New-Object Live.Win+Point; [void][Live.Win]::GetCursorPos([ref]$home0)
$script:panel = Get-Panel
if ($Step -notin 'hover', 'cold' -and $script:panel -eq [IntPtr]::Zero) { 'the panel is not loaded in explorer'; exit 4 }
if ($Step -eq 'cold' -and $script:panel -ne [IntPtr]::Zero) { 'the panel is already loaded in explorer: nothing cold to test'; exit 4 }

try {
    foreach ($taskbar in Get-Bars) {
        "$($taskbar.Name) taskbar (scale $($taskbar.Scale), full-screen window: $(Get-Covering $taskbar))"
        switch ($Step) {
            'hover' {
                if (Wait-Bar $taskbar) { Pass "comes up ($(Get-Raised $taskbar) px)" } else { Skip $script:blocker }
            }
            'cold' {
                if ($script:panel -ne [IntPtr]::Zero) { continue }  # loaded by the first bar's click
                if (-not (Move-ToPin $taskbar)) { Skip $script:blocker; continue }
                if (-not (Click-Pin)) { Skip 'the mouse was moved'; continue }
                $started = Get-Date
                do {
                    Start-Sleep -Milliseconds 100
                    $script:panel = Get-Panel
                } while (($script:panel -eq [IntPtr]::Zero -or (Ask Open) -ne 1) -and ((Get-Date) - $started).TotalSeconds -lt 15)
                if ($script:panel -eq [IntPtr]::Zero) { Fail 'the click did not load the panel'; continue }
                Check ((Ask Open) -eq 1) "the first click loads and opens it ($([int]((Get-Date) - $started).TotalMilliseconds) ms after the click)"
                Start-Sleep -Milliseconds 600
                Save-Shot $taskbar 'cold'
                Close-WithEscape
            }
            'click' {
                $folder = Get-Folder
                if (-not (Move-ToPin $taskbar)) { Skip $script:blocker; continue }
                if (-not (Click-Pin)) { Skip 'the mouse was moved'; continue }
                Start-Sleep -Milliseconds 70
                $mid = Save-Shot $taskbar 'opening'
                Start-Sleep -Milliseconds 900
                if ((Ask Open) -ne 1) { Fail 'a click on the pin did not open the panel'; continue }
                Pass 'a click on the pin opens the panel'
                $mid
                Check ((Ask Items) -eq @($folder.items).Count) "shows $(Ask Items) items (config has $(@($folder.items).Count))"
                Check ([Live.Win]::GetForegroundWindow() -eq $script:panel) 'the panel has the keyboard'
                Save-Shot $taskbar 'root'
                $seenRoot = [Live.Win]::Clear($script:panel)
                Check ($seenRoot -gt 500) "its items can be seen ($seenRoot bright pixels)"
                # Onto the panel's title, and wait out the taskbar's auto-hide delay.
                $r = Get-Rect $script:panel
                [void][Live.Win]::SetCursorPos([int](($r.L + $r.R) / 2), [int]($r.T + 30 * $taskbar.Scale)); Move-Jiggle 0
                Start-Sleep -Seconds 3
                Check ((Get-Raised $taskbar) -ge 46 * $taskbar.Scale) "the taskbar stays up with the pointer on the panel ($(Get-Raised $taskbar) px)"
                Check ((Ask Open) -eq 1) 'and the panel stays open'
                Test-Stays 'with the pointer away from both'
                $subfolder = @($folder.items | Where-Object { $_.items }) | Select-Object -First 1
                if ($subfolder) {
                    $index = [array]::IndexOf(@($folder.items | ForEach-Object name), $subfolder.name)
                    $cell = Ask Cell $index
                    if ($cell -ne -1 -and (Click-Panel (Get-ScreenPoint $cell))) {
                        Start-Sleep -Milliseconds 70
                        Save-Shot $taskbar 'stepping'
                        Start-Sleep -Milliseconds 600
                        Check ((Ask Depth) -eq 1 -and (Ask Items) -eq @($subfolder.items).Count) "into '$($subfolder.name)' (depth $(Ask Depth), $(Ask Items) items)"
                        Save-Shot $taskbar 'inside'
                        Test-Stays 'in the subfolder, with the pointer away from both'
                        Start-Sleep -Milliseconds 600  # well after the step's animation has ended
                        $seen = [Live.Win]::Clear($script:panel)
                        Check ($seen -gt 500) "and they can still be seen once the step is over ($seen bright pixels)"
                        $back = Ask Back
                        if ($back -ne -1 -and (Click-Panel (Get-ScreenPoint $back))) {
                            Start-Sleep -Milliseconds 600
                            Check ((Ask Depth) -eq 0) 'the back button returns'
                            Start-Sleep -Milliseconds 600
                            $seen = [Live.Win]::Clear($script:panel)
                            Check ($seen -gt $seenRoot * 0.8) "and the first page is seen as before ($seen bright pixels)"
                        } else { Skip 'could not click the back button' }
                    } else { Skip 'could not click the subfolder' }
                }
                Close-WithEscape
                Check ((Ask Open) -eq 0) 'Esc closes it'
                Test-Hides

                if (Open-ByClick $taskbar) {
                    [void](Move-ToPin $taskbar)
                    if ((Ask Open) -eq 1 -and (Click-Pin)) {
                        Start-Sleep -Milliseconds 900
                        Check ((Ask Open) -eq 0) 'a second click on the pin closes it'
                    } else { Fail 'the panel closed while the pointer moved back to the pin' }
                } else { Fail $script:blocker }

                if (Open-ByClick $taskbar) {
                    $p = Get-BarePoint $taskbar
                    if ($p) { [void][Live.Win]::SetCursorPos($p.X, $p.Y); Start-Sleep -Milliseconds 300 }
                    if ($p -and [Live.Win]::GetAncestor([Live.Win]::WindowFromPoint($p), 2) -eq $taskbar.Window) {
                        Send-Click
                        Start-Sleep -Milliseconds 900
                        Check ((Ask Open) -eq 0) "a click on bare taskbar (at $($p.X),$($p.Y)) closes it"
                        $front = Get-Name ([Live.Win]::GetForegroundWindow())
                        Check ($front -notmatch 'StartMenuExperienceHost|SearchHost') "and opened nothing (in front: $front)"
                    } else { Skip 'no bare spot found on this taskbar'; Close-WithEscape }
                } else { Fail $script:blocker }
            }
            'launch' {
                if (-not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                foreach ($item in $Items) {
                    if ((Ask Open) -ne 1 -and -not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                    $folder = Get-Folder
                    foreach ($name in ($Into -split '/' | Where-Object { $_ })) { $folder = Enter-Folder $folder $name }
                    if (-not $folder) { Skip 'could not step into the folder'; Close-WithEscape; continue }
                    $index = [array]::IndexOf(@($folder.items | ForEach-Object name), $item)
                    if ($index -lt 0) { throw "there is no '$item' to click" }
                    $cell = Ask Cell $index
                    if ($cell -ne -1 -and (Click-Panel (Get-ScreenPoint $cell))) {
                        Start-Sleep -Milliseconds 1200
                        Check ((Ask Open) -eq 0) "chose '$item' and the panel closed"
                        if ($ExpectFront[$item]) { Test-Front $ExpectFront[$item] "'$item'" }
                    } else { Skip "could not click '$item'"; Close-WithEscape }
                }
            }
            'scroll' {
                if (-not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                $folder = Get-Folder
                foreach ($name in ($Into -split '/' | Where-Object { $_ })) { $folder = Enter-Folder $folder $name }
                if (-not $folder) { Skip 'could not step into the folder'; Close-WithEscape; continue }
                $r = Get-Rect $script:panel
                $m = $taskbar.Monitor
                Check ((Ask MaxScroll) -gt 0) "there is something to scroll ($(Ask MaxScroll) px)"
                Check (($r.R - $r.L) -le ($m.R - $m.L) * 0.55 -and ($r.B - $r.T) -le ($m.B - $m.T) * 0.75) "the panel is $($r.R - $r.L)x$($r.B - $r.T) on a $($m.R - $m.L)x$($m.B - $m.T) monitor"
                Save-Shot $taskbar 'long'
                [void][Live.Win]::SetCursorPos([int](($r.L + $r.R) / 2), [int](($r.T + $r.B) / 2)); Move-Jiggle 0
                Start-Sleep -Milliseconds 200
                [Live.Win]::mouse_event(0x800, 0, 0, -360, [IntPtr]::Zero)
                Start-Sleep -Milliseconds 700
                $wheeled = Ask Scroll
                Check ($wheeled -gt 0) "the wheel scrolls (now at $wheeled px)"
                $thumb = Ask Thumb
                if ($thumb -ne -1) {
                    $at = Get-ScreenPoint $thumb
                    [void][Live.Win]::SetCursorPos($at.X, $at.Y); Start-Sleep -Milliseconds 200
                    if ([Live.Win]::WindowFromPoint($at) -eq $script:panel) {
                        $way = if ($wheeled -ge (Ask MaxScroll)) { -1 } else { 1 }  # at the end: drag back up
                        [Live.Win]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 80
                        for ($i = 1; $i -le 10; $i++) { [void][Live.Win]::SetCursorPos($at.X, $at.Y + $way * [int]($i * 12 * $taskbar.Scale)); Move-Jiggle $i; Start-Sleep -Milliseconds 30 }
                        [Live.Win]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
                        Start-Sleep -Milliseconds 300
                        Check ($way * ((Ask Scroll) - $wheeled) -gt 0) "dragging the thumb $(if ($way -gt 0) { 'down' } else { 'up' }) scrolls (now at $(Ask Scroll) px)"
                        Check ((Ask Open) -eq 1) 'and leaves the panel open'
                        Save-Shot $taskbar 'scrolled'
                    } else { Skip 'the thumb is covered' }
                } else { Fail 'no scrollbar thumb' }
                Close-WithEscape
            }
            'list' {
                if (-not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                foreach ($name in $Items) {
                    if ((Ask Open) -ne 1 -and -not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                    $folder = Get-Folder
                    foreach ($part in ($Into -split '/' | Where-Object { $_ })) { $folder = Enter-Folder $folder $part }
                    if (-not $folder) { Skip 'could not step into the folder'; Close-WithEscape; continue }
                    $index = [array]::IndexOf(@($folder.items | ForEach-Object name), $name)
                    if ($index -lt 0) { throw "there is no '$name' there" }
                    $cell = Ask Cell $index
                    if ($cell -eq -1) { Skip "'$name' is scrolled out of view"; Close-WithEscape; continue }
                    $at = Get-ScreenPoint $cell
                    if (-not (Click-Right $at)) { Skip "could not right-click '$name'"; Close-WithEscape; continue }
                    for ($i = 0; $i -lt 40 -and (Get-List) -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 100 }
                    Start-Sleep -Milliseconds 600
                    $list = Get-List
                    if ($list -eq [IntPtr]::Zero -or (Ask List) -eq 0) { Fail "right-click on '$name' shows no list (in front: $(Get-Front))"; Close-WithEscape; continue }
                    $r = Get-Rect $list
                    $iconTop = $at.Y - 12 * $taskbar.Scale
                    $bottom = $r.B - 13 * $taskbar.Scale  # the list leaves this much of its window clear
                    Check ($bottom -le $iconTop -and $bottom -ge $iconTop - 16 * $taskbar.Scale) "the list of '$name' sits on its icon ($([int]($iconTop - $bottom)) px above, centred $([int](($r.L + $r.R) / 2 - $at.X)) px off)"
                    "           rows: $(Get-ListRows $list $name)"
                    Start-Sleep -Seconds 3
                    Check ((Get-Raised $taskbar) -ge 46 * $taskbar.Scale) "the taskbar stays up under the list ($(Get-Raised $taskbar) px)"
                    Check ((Ask Open) -eq 1 -and (Ask List) -ne 0) 'and the panel and the list stay'
                    [Live.Win]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 80; [Live.Win]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero)
                    Start-Sleep -Seconds 2
                    Check ((Ask List) -eq 0 -and (Ask Open) -eq 1) 'Esc closes the list and leaves the panel'
                    Check ([Live.Win]::GetForegroundWindow() -eq $script:panel) "the panel has the keyboard again (in front: $(Get-Front))"
                    Check ((Get-Raised $taskbar) -ge 46 * $taskbar.Scale) "the taskbar is still up ($(Get-Raised $taskbar) px)"
                    Close-WithEscape
                }
            }
            'menu' {
                # The right-click menu of an app inside -Into, and the two entries that start something
                # harmless. "Run as administrator" is left alone: it would put up a consent prompt.
                if (-not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                $folder = Get-Folder
                foreach ($name in ($Into -split '/' | Where-Object { $_ })) { $folder = Enter-Folder $folder $name }
                if (-not $folder) { Skip 'could not step into the folder'; Close-WithEscape; continue }
                $entries = @($folder.items)
                $index = 0..($entries.Count - 1) | Where-Object { -not $entries[$_].items -and $entries[$_].target -match '^[A-Za-z]:\\.+\.exe$' } | Select-Object -First 1
                if ($null -eq $index) { Skip 'no program to right-click there'; Close-WithEscape; continue }
                $at = Get-ScreenPoint (Ask Cell $index)
                $menu = @(Open-Menu $at)
                $names = ($menu | ForEach-Object Name) -join ' | '
                Check ($menu.Count -eq 4 -and $names -match '^Open \| Run as administrator \| Open file location \| Edit folders') "right-click shows a menu ($names)"
                if (-not $menu.Count) { Close-WithEscape; continue }
                Save-Shot $taskbar 'menu'
                [void][Live.Win]::SetCursorPos([int]($menu[0].Rect.X + 20), [int]($menu[0].Rect.Y + 8)); Move-Jiggle 0
                Start-Sleep -Seconds 3
                Check ((Get-Raised $taskbar) -ge 46 * $taskbar.Scale -and (Get-Menu) -ne [IntPtr]::Zero) "the taskbar and the menu stay up ($(Get-Raised $taskbar) px)"
                [Live.Win]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero); [Live.Win]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero)
                Start-Sleep -Milliseconds 700
                Check ((Get-Menu) -eq [IntPtr]::Zero -and (Ask Open) -eq 1) 'Esc closes the menu and leaves the panel'

                $shell = New-Object -ComObject Shell.Application
                $before = @($shell.Windows() | ForEach-Object { $_.HWND })
                $entry = @(Open-Menu $at) | Where-Object Name -eq 'Open file location'
                if ($entry -and (Click-Entry $entry)) {
                    Start-Sleep -Seconds 4
                    Check ((Ask Open) -eq 0) "'Open file location' closes the panel"
                    $where = Split-Path $entries[$index].target
                    $shown = @($shell.Windows() | Where-Object { $_.Document.Folder.Self.Path -eq $where })
                    Check ($shown.Count -ge 1) "and a File Explorer window shows $where"
                    Test-Front 'CabinetWClass' 'that window'
                    $shown | Where-Object { $_.HWND -notin $before } | ForEach-Object { $_.Quit() }  # only one this opened
                } else { Fail "could not choose 'Open file location'"; Close-WithEscape }

                if (-not (Open-ByClick $taskbar)) { Skip $script:blocker; continue }
                $folder = Get-Folder
                foreach ($name in ($Into -split '/' | Where-Object { $_ })) { $folder = Enter-Folder $folder $name }
                $config = (Get-FileHash (Join-Path $Data 'config.json')).Hash
                $running = @(Get-Process TbfSettings -ErrorAction SilentlyContinue).Id
                $entry = @(Open-Menu (Get-ScreenPoint (Ask Cell $index))) | Where-Object Name -like 'Edit folders*'
                if ($entry -and (Click-Entry $entry)) {
                    $started = @()
                    for ($i = 0; $i -lt 50 -and -not $started; $i++) {
                        Start-Sleep -Milliseconds 200
                        $started = @(Get-Process TbfSettings -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $running })
                    }
                    Check ($started.Count -eq 1) "'Edit folders' starts the editor ($($started.Path))"
                    Check ((Ask Open) -eq 0) 'and closes the panel'
                    Test-Front '\(TbfSettings\)' 'the editor'
                    Start-Sleep -Seconds 1
                    $started | Stop-Process  # ended, not closed: closing it would save the configuration
                    Check ((Get-FileHash (Join-Path $Data 'config.json')).Hash -eq $config) 'and the configuration is as it was'
                } else { Fail "could not choose 'Edit folders'"; Close-WithEscape }
            }
            'measure' {
                $pin = Get-Pin $taskbar
                if (-not $pin) { Skip 'the pin is not on this taskbar'; continue }
                function Sample {
                    Start-Sleep -Seconds 3
                    $p = Get-Process -Id (Get-ExplorerId)
                    [pscustomobject]@{ Handles = $p.HandleCount; Gdi = [Live.Win]::GetGuiResources($p.Handle, 0); User = [Live.Win]::GetGuiResources($p.Handle, 1)
                        PrivateMB = [math]::Round($p.PrivateMemorySize64 / 1MB, 1); Threads = $p.Threads.Count }
                }
                $anchorY = [int]($taskbar.Monitor.B - 48 * $taskbar.Scale)
                $entries = @((Get-Folder).items)  # not $items: that is the -Items parameter, of strings
                function Toggle([int]$count) {
                    for ($i = 0; $i -lt $count; $i++) {
                        # Opened by message, so nothing else keeps it from popping up over someone's full screen.
                        for ($w = 0; $w -lt $WaitForBarSeconds / 5 -and (Get-Covering $taskbar); $w++) { Start-Sleep -Seconds 5 }
                        if (Get-Covering $taskbar) { throw "not opening the panel over $(Get-Covering $taskbar)" }
                        [void](Wait-Quiet)  # it takes the keyboard when it opens: not while someone is typing
                        if (-not [Live.Win]::Open($script:panel, [int]$pin.X, $anchorY, $PinAppId)) { throw 'the panel refused to open' }
                        Start-Sleep -Milliseconds 350
                        [void][Live.Win]::PostMessage($script:panel, 0x100, [IntPtr]0x27, [IntPtr]::Zero)  # select
                        Start-Sleep -Milliseconds 120  # a question would be answered ahead of the posted key
                        $selected = Ask Selected
                        # Enter on anything but a folder would start a program.
                        if ($selected -ge 0 -and @($entries[$selected].items | Where-Object { $_ }).Count) {
                            [void][Live.Win]::PostMessage($script:panel, 0x100, [IntPtr]0x0D, [IntPtr]::Zero)  # into the folder
                            Start-Sleep -Milliseconds 300
                            [void][Live.Win]::PostMessage($script:panel, 0x100, [IntPtr]0x08, [IntPtr]::Zero)  # back
                        } else { $script:flat++ }
                        Start-Sleep -Milliseconds 300
                        [void][Live.Win]::PostMessage($script:panel, 0x100, [IntPtr]0x1B, [IntPtr]::Zero)
                        Start-Sleep -Milliseconds 300
                    }
                }
                $script:flat = 0
                Toggle 20
                $a = Sample; Toggle ([int]($Cycles / 2)); $b = Sample; Toggle ([int]($Cycles / 2)); $c = Sample
                "  after 20 opens      $($a | ConvertTo-Json -Compress)"
                "  after $($Cycles / 2) more    $($b | ConvertTo-Json -Compress)"
                "  after $Cycles more    $($c | ConvertTo-Json -Compress)"
                if ($script:flat) { "  ($script:flat of the opens did not step into a folder: the first item is not one)" }
            }
        }
    }
} finally {
    [void][Live.Win]::SetCursorPos($home0.X, $home0.Y)
}
"failed: $script:failed, not run: $script:notRun"
exit $(if ($script:failed) { 1 } elseif ($script:notRun) { 4 } else { 0 })
