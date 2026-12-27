# Runs the leak test matrix on a copy of the built binaries, so that rebuilding does not disturb a
# run in progress. Canaries (a deliberate leak of one kind per open) must fail on their own line;
# everything else must pass. Exit code: the number of runs that did not do what they should.
#
# Runs go side by side, each in its own process with its own data and its own windows to look at, so
# the whole matrix takes about as long as its longest row. Keep it that way: what a run can detect
# depends on how often it opens the panel and on its limits, so make it quicker by waiting less or by
# running more side by side, never by doing or allowing less. (Most of a row's time is spent waiting
# for the screen: one row uses a few seconds of processor time in ten minutes.) How many run at a time
# depends on what the computer can bear without its mouse and windows getting slow: -Jobs at most.
#
#   .\run-leaktests.ps1                  the whole matrix
#   .\run-leaktests.ps1 -Only canary*    some of it
#   .\run-leaktests.ps1 -From build\bank\<hash>    binaries kept from an earlier build
#   .\run-leaktests.ps1 -Info            also the runs that only report, and pass or fail nothing
#   .\run-leaktests.ps1 -Jobs 1          one at a time
#   .\run-leaktests.ps1 -NoPictures      without the picture checks, which show (off screen) and copy
#                                        the test's own panel
param([string[]]$Only = '*', [string]$From = 'build', [int]$Jobs = 8, [switch]$Info, [switch]$NoPictures)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$work = Join-Path $root 'build\leakrun'
$logs = Join-Path $work 'logs'
New-Item -ItemType Directory -Force $logs | Out-Null
foreach ($file in 'leaktest.exe', 'TbfShell.dll', 'TbfShellTest_d.dll', 'TbfControl.dll', 'TbfOpen.exe', 'noop.exe') {
    Copy-Item (Join-Path $root "$From\$file") $work -Force
}

# How few openings are enough: the total number of blocks goes up and down by a hundred or more, with what Windows
# puts by for later, and telling a leak from that took a thousand openings. The size of block that grew the most does
# not: over a hundred openings it was 0 to 14 without a leak, and 100 to 983 in the canaries, which leave one block or
# more behind each time. So that is judged too ("blocks of one size"), and catches one block in four openings.
#
# Load/unload is measured with a host that has no graphics card driver in it (--software-host):
# NVIDIA's keeps a block or so for every thread that comes and goes, whoever makes it. The two
# "info" runs show that with the driver present, with the real DLL and with an empty one; they are
# reported, not passed or failed.
# name, DLL, cycles, load/unload rounds, options, canary kind (-1: info), the line a canary must fail on
$runs = @(
    @('cycles',          'TbfShell.dll',       400,  0,   @('--paced'),                    0, ''),
    @('cycles-fast',     'TbfShell.dll',       500,  0,   @(),                             0, ''),
    @('cycles-nav',      'TbfShell.dll',       80,  0,   @('--nav'),                      0, ''),
    @('reloads',         'TbfShell.dll',       0,    400, @('--software-host'),            0, ''),
    @('reloads-noopen',  'TbfShell.dll',       0,    400, @('--software-host', '--no-open'), 0, ''),
    @('control-reloads', 'TbfControl.dll',     0,    400, @('--software-host'),            0, ''),
    # Really starting a program, a new one every open: the panel hands it to TbfOpen.exe. The control
    # is the host starting the same programs with ShellExecute itself, which is what we keep out of
    # explorer; it is reported, not judged.
    @('launches',        'TbfShell.dll',       60,  0,   @('--launch'),                   0, ''),
    @('launch-control',  'TbfShell.dll',       200,  0,   @('--launch-control'),          -1, ''),
    @('driver-reloads',  'TbfShell.dll',       0,    300, @(),                            -1, ''),
    @('driver-control',  'TbfControl.dll',     0,    300, @(),                            -1, ''),
    @('debug',           'TbfShellTest_d.dll', 200,  100, @('--software-host', '--paced'), 0, ''),
    @('debug-nav',       'TbfShellTest_d.dll', 60,   0,   @('--nav'),                      0, ''),
    # Windows' colours change between every two openings, so the bubble's colours are redone each time.
    @('themes',          'TbfShellTest_d.dll', 200,   0,   @('--paced'),                    0, ''),
    # Everything made again at every opening, as after a lost device: our own part of that, in a host
    # with no graphics driver (which keeps blocks of its own for every device made).
    @('remake',          'TbfShellTest_d.dll', 200,   0,   @('--software-host', '--paced'), 0, ''),
    # A paged folder, turned every way there is: wheel, dots, dragging, keys, and closed mid-slide.
    @('pages',           'TbfShell.dll',       80,   0,   @('--pages'),                    0, ''),
    @('debug-pages',     'TbfShellTest_d.dll', 60,   0,   @('--pages'),                    0, ''),
    # Folders of a size and an order of their own: from the bottom up, by columns, always as large, and larger than the one
    # they are in. Arrows, the wheel, the scrollbar and moving things in each.
    @('orders',          'TbfShell.dll',       60,   0,   @('--orders'),                   0, ''),
    @('debug-orders',    'TbfShellTest_d.dll', 60,   0,   @('--orders'),                   0, ''),
    # Animation effects off (Settings > Accessibility > Visual effects): everything is at once, which
    # is a path of its own through the folder steps, the page turns and the window pictures.
    @('still-nav',       'TbfShellTest_d.dll', 60,   0,   @('--nav'),                      0, ''),
    @('still-pages',     'TbfShellTest_d.dll', 60,   0,   @('--pages'),                    0, ''),
    @('still-previews',  'TbfShellTest_d.dll', 100,   0,   @('--preview'),                  0, ''),
    # Showing an item's open windows: every open also lists the desktop's windows, of which the
    # host has two dozen of its own here.
    @('previews',        'TbfShell.dll',       150,  0,   @('--preview'),                  0, ''),
    @('debug-previews',  'TbfShellTest_d.dll', 100,   0,   @('--preview'),                  0, ''),
    # Pins asked for, as the editor does: the folder is checked, the shortcut read and the taskbar's list
    # gone through. The test DLL stops short of changing it.
    @('pins',            'TbfShellTest_d.dll', 100,   0,   @('--pins'),                     0, ''),
    @('canary-pins',     'TbfShellTest_d.dll', 60,   0,   @('--pins'),                     11, 'blocks of one size'),
    # The pin's button moving under an open folder, also during a step into a folder.
    @('follow',          'TbfShell.dll',       120,  0,   @('--follow'),                   0, ''),
    @('still-follow',    'TbfShellTest_d.dll', 60,   0,   @('--follow'),                   0, ''),
    @('canary-follow',   'TbfShellTest_d.dll', 60,   0,   @('--follow'),                   12, 'blocks of one size'),
    # Opened from the Dock of RustyFiles: on every side, in other colours each time, and owned meanwhile by a window
    # that stands in for the folder and goes in every way there is.
    @('dock',            'TbfShell.dll',       120,  0,   @('--dock'),                     0, ''),
    @('debug-dock',      'TbfShellTest_d.dll', 60,   0,   @('--dock'),                     0, ''),
    @('canary-dock',     'TbfShellTest_d.dll', 60,   0,   @('--dock'),                     17, 'blocks of one size'),
    # The same folder from Windows' taskbar and from the Dock by turns, with the menus and window pictures of either.
    @('menus',           'TbfShell.dll',       80,   0,   @('--menus'),                    0, ''),
    @('debug-menus',     'TbfShellTest_d.dll', 60,   0,   @('--menus'),                    0, ''),
    @('canary-menus',    'TbfShellTest_d.dll', 60,   0,   @('--menus'),                    18, 'blocks of one size'),
    # On a taskbar that another program has styled: its elements are read at every opening, and the panel takes their
    # colours and shapes, others each time.
    @('styled',          'TbfShellTest_d.dll', 100,  0,   @('--styled'),                   0, ''),
    @('canary-styled',   'TbfShellTest_d.dll', 60,   0,   @('--styled'),                   19, 'blocks of one size'),
    # Looking for things in every folder, the question before everything is opened, and changing the folders:
    # renaming, moving by hand and by keys, removing and putting back. An opening of these draws the panel some
    # sixty times and waits for the screen each time, so they are fewer; the debug DLL counts our own blocks
    # exactly, however few there are.
    @('work',            'TbfShell.dll',       50,   0,   @('--work'),                     0, ''),
    @('debug-work',      'TbfShellTest_d.dll', 30,   0,   @('--work'),                     0, ''),
    @('canary-work',     'TbfShellTest_d.dll', 50,   0,   @('--work'),                     13, 'blocks of one size'),
    # A live folder: other files every time, into a directory and back, a file dragged out.
    @('files',           'TbfShell.dll',       100,   0,   @('--files'),                    0, ''),
    @('debug-files',     'TbfShellTest_d.dll', 60,   0,   @('--files'),                    0, ''),
    @('canary-files',    'TbfShellTest_d.dll', 60,   0,   @('--files'),                    14, 'blocks of one size'),
    # What is dragged in from outside, as TbfOpen.exe tells of it: only the test DLL takes its word that there is a drag.
    @('drop',            'TbfShellTest_d.dll', 100,   0,   @('--drop'),                     0, ''),
    @('still-drop',      'TbfShellTest_d.dll', 60,   0,   @('--drop'),                     0, ''),
    @('canary-drop',     'TbfShellTest_d.dll', 60,   0,   @('--drop'),                     21, 'blocks of one size'),
    # The bars under the folders' buttons, as windows come and go and the buttons move.
    @('marks',           'TbfShellTest_d.dll', 100,   0,   @('--marks'),                    0, ''),
    @('canary-marks',    'TbfShellTest_d.dll', 60,   0,   @('--marks'),                    15, 'blocks of one size'),
    # The same on the icons themselves, where there is a way to them: another button is the folder's each time, on a taskbar
    # of another look, so every layer is made for one pass and taken away or changed in the next.
    @('icons',           'TbfShellTest_d.dll', 100,   0,   @('--icons'),                    0, ''),
    @('canary-icons',    'TbfShellTest_d.dll', 60,   0,   @('--icons'),                    20, 'blocks of one size'),
    # And with buttons of Windows' own kind, which are only told that something is running.
    @('buttons',         'TbfShellTest_d.dll', 100,   0,   @('--buttons'),                  0, ''),
    @('canary-buttons',  'TbfShellTest_d.dll', 60,   0,   @('--buttons'),                  20, 'blocks of one size'),
    # The same work as above while another process reads the panel without a pause, as Narrator would, and goes
    # on reading while the DLL leaves.
    @('reader',          'TbfShell.dll',       60,   0,   @('--reader'),                   0, ''),
    @('canary-reader',   'TbfShellTest_d.dll', 60,   0,   @('--reader'),                   16, 'blocks of one size'),
    # Something that was handed out is held on to when the DLL is to leave: it stays until that is let go of, then leaves.
    @('held',            'TbfShellTest_d.dll', 0,    60,  @('--software-host', '--held'),  0, ''),
    @('canary-held',     'TbfShellTest_d.dll', 0,    60,  @('--software-host', '--held'),  22, 'handles'),
    # From right to left, and with the taskbar on other sides of the screen.
    @('arabic',          'TbfShell.dll',       60,   0,   @('--nav'),                      0, ''),
    @('arabic-pages',    'TbfShell.dll',       60,   0,   @('--pages'),                    0, ''),
    @('side-top',        'TbfShellTest_d.dll', 60,   0,   @('--pages'),                    0, ''),
    @('side-left',       'TbfShellTest_d.dll', 60,   0,   @('--nav'),                      0, ''),
    @('canary-preview',  'TbfShellTest_d.dll', 100,   0,   @('--preview'),                  9, 'window pictures left'),
    @('canary-identity', 'TbfShellTest_d.dll', 100,   0,   @('--preview'),                  10, 'blocks of one size'),
    @('canary-surface',  'TbfShellTest_d.dll', 200,   0,   @('--paced'),                    1, 'GPU MB|private MB|heap'),
    @('canary-bytes',    'TbfShellTest_d.dll', 200,   0,   @('--paced'),                    2, 'blocks of one size|own C\+\+ blocks'),
    @('canary-bitmap',   'TbfShellTest_d.dll', 200,   0,   @('--paced'),                    3, 'GPU MB|private MB|heap'),
    @('canary-handle',   'TbfShellTest_d.dll', 200,   0,   @('--paced'),                    4, 'handles'),
    # The load/unload path has its own warm-up and its own gate, so it needs canaries of its own:
    # 32 bytes and 16 KB outside the heaps, once per load.
    # Stepping into folders animates the panel; this one keeps an animation from every step.
    @('canary-animation', 'TbfShellTest_d.dll', 60,  0,   @('--nav'),                      8, 'blocks of one size|own C\+\+ blocks'),
    @('canary-launch',   'TbfShellTest_d.dll', 60,  0,   @('--launch'),                   6, 'blocks of one size|own C\+\+ blocks'),
    @('canary-launch-handle', 'TbfShellTest_d.dll', 60,  0, @('--launch'),                7, 'handles'),
    @('canary-reload-bytes', 'TbfShellTest_d.dll', 0,  400, @('--software-host'),            2, 'blocks of one size'),
    @('canary-reload-pages', 'TbfShellTest_d.dll', 0,  600, @('--software-host'),            5, 'private MB')
)

# Longest first, so that no long run is left to the end on its own. The rest follow as listed.
$slowFirst = 'work', 'reader', 'canary-reader', 'debug-work', 'canary-work', 'cycles-nav', 'pages', 'debug-nav', 'debug', 'cycles-fast', 'canary-launch-handle', 'launches', 'canary-launch',
             'still-nav', 'previews', 'follow', 'pins', 'canary-pins', 'canary-reload-pages', 'canary-reload-bytes', 'reloads',
             'debug-pages', 'cycles'

function Start-Run($run, $again = $false) {
    $name, $dll, $cycles, $rounds, $options, $canary, $line = $run
    # A fresh data directory: some runs rewrite config.json.
    $data = Join-Path $work "data-$name"
    $env:TBF_TEST_SOURCE = "-$name"  # inherited by the process, as below
    $env:TBF_TEST_LANGUAGE = if ($name -like 'arabic*') { 'ar' } else { $null }  # for the data
    & (Join-Path $PSScriptRoot 'make-testdata.ps1') -out $data -Program (Join-Path $work 'noop.exe') | Out-Null
    $log = Join-Path $logs "$name.log"
    $arguments = @("`"$(Join-Path $work $dll)`"", "`"$data`"", $cycles, $rounds) + $options
    $env:TBF_TEST_LEAK = if ($canary -gt 0) { "$canary" } else { $null }  # inherited by the process
    $env:TBF_TEST_THEMES = if ($name -eq 'themes') { '1' } else { $null }
    $env:TBF_TEST_REMAKE = if ($name -eq 'remake') { '1' } else { $null }
    $env:TBF_TEST_STILL = if ($name -like 'still-*') { '1' } else { $null }
    $env:TBF_TEST_DRAG = if ($name -like '*drop') { '1' } else { $null }
    $env:TBF_TEST_MARKS = if ($name -match '(marks|icons|buttons)$') { '1' } else { $null }
    $env:TBF_TEST_SIDE = if ($name -like 'side-*') { $name.Substring(5) } else { $null }
    $process = Start-Process (Join-Path $work 'leaktest.exe') -ArgumentList $arguments -RedirectStandardOutput $log -NoNewWindow -PassThru
    $null = $process.Handle  # or the exit code is lost
    $env:TBF_TEST_LEAK = $env:TBF_TEST_THEMES = $env:TBF_TEST_REMAKE = $env:TBF_TEST_STILL = $env:TBF_TEST_SOURCE = $env:TBF_TEST_MARKS = $env:TBF_TEST_SIDE = $env:TBF_TEST_LANGUAGE = $env:TBF_TEST_DRAG = $null
    [pscustomobject]@{ Run = $run; Process = $process; Log = $log; Started = Get-Date; Paused = $false; Again = $again }
}

# Says how a finished run did; true if it did what it should.
function Complete-Run($job) {
    $name, $dll, $cycles, $rounds, $options, $canary, $line = $job.Run
    $code = $job.Process.ExitCode
    $text = [string](Get-Content $job.Log -Raw)
    if ($canary -lt 0) {
        $ok = $code -ne 4
        $growth = [regex]::Match($text, '(?m)^\s+heap blocks\s+([+-][\d.]+)').Groups[1].Value
        $verdict = if ($ok) { "info: heap blocks $growth" } else { 'DID NOT RUN AS INTENDED' }
    } elseif ($canary) {
        # Caught means: something grew (1) or was not given back (3), and on the expected line.
        $ok = ($code -eq 1 -or $code -eq 3) -and ($text -match "(?m)^\s+($line)[^\r\n]*<-- LEAK")
        $verdict = if ($ok) { 'caught, as it should be' } else { "NOT CAUGHT (exit $code)" }
    } else {
        $ok = $code -eq 0
        $verdict = switch ($code) { 0 { 'pass' } 1 { 'GREW' } 3 { 'KEPT SOMETHING' } 4 { 'DID NOT RUN AS INTENDED' } default { "exit $code" } }
    }
    # A row that lost a step says nothing about leaks: at a computer in use, a real key or a slow program can get between.
    # It is run once more. One that found a leak is not.
    if ($code -eq 4 -and -not $job.Again) {
        Copy-Item $job.Log ($job.Log -replace '\.log$', '.lost.log') -Force
        # A panel hears of every real drag there is, and starts to follow it: that is what a row with drags of its own loses.
        $drags = @(Get-Content (Join-Path $work "data-$name\shell.log") -ErrorAction SilentlyContinue | Where-Object {
            $_ -like '*something is being dragged*' -and $_.Substring(0, 18) -ge $job.Started.ToString('MM-dd HH:mm:ss.fff') }).Count
        $why = if ($drags) { " (something was really dragged here meanwhile, $drags times)" }
        Write-Host ("{0,-20} lost a step, and is run again: {1}{2}" -f $name, [regex]::Match($text, 'NOT AS ASKED: ([^\r\n]*)').Groups[1].Value, $why)
        return 'again'
    }
    $summary = "{0,-20} {1,-28} {2,5:N0} s" -f $name, $verdict, ((Get-Date) - $job.Started).TotalSeconds
    Write-Host $summary
    Add-Content (Join-Path $logs 'summary.txt') $summary
    $ok
}

$order = { $at = [array]::IndexOf($slowFirst, $_[0]); if ($at -lt 0) { $slowFirst.Count } else { $at } }
$queue = [Collections.Generic.List[object]]::new()
$all = $Only.Count -eq 1 -and $Only[0] -eq '*'
foreach ($run in ($runs | Sort-Object -Property $order -Stable)) {
    # The runs that only report are left out unless asked for, by -Info or by name.
    if (($Only | Where-Object { $run[0] -like $_ }) -and ($run[5] -ge 0 -or $Info -or -not $all)) { $queue.Add($run) }
}

# All windows and the mouse share one lock of Windows', and sixteen of these runs can crowd it until the mouse drags,
# with the processor half idle. So someone at work here comes first: another run is started only while a call that needs
# that lock is quick, and the newest are paused while it is slow. Free, it takes less than 0.1 ms.
Add-Type -Namespace Tbf -Name Crowd -MemberDefinition @'
[DllImport("user32.dll")] static extern bool GetCursorPos(out long at);
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr process);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr process);
public static double Wait() {
    var took = new double[41];
    for (int i = 0; i < took.Length; i++) {
        long at, since = System.Diagnostics.Stopwatch.GetTimestamp();
        GetCursorPos(out at);
        took[i] = (System.Diagnostics.Stopwatch.GetTimestamp() - since) * 1000.0 / System.Diagnostics.Stopwatch.Frequency;
        System.Threading.Thread.Sleep(8);
    }
    System.Array.Sort(took);
    return took[took.Length / 2];
}
'@

$wrong = 0
$running = @()
$began = $lastStart = $lastPause = Get-Date
$slow = $quick = $most = 0
try {
    while ($queue.Count -or $running.Count) {
        $wait = [Tbf.Crowd]::Wait()
        $slow = if ($wait -gt 0.45) { $slow + 1 } else { 0 }
        $quick = if ($wait -lt 0.2) { $quick + 1 } else { 0 }
        $active = @($running | Where-Object { -not $_.Paused })
        $paused = @($running | Where-Object { $_.Paused })
        $settled = ((Get-Date) - $lastStart).TotalSeconds -gt 3
        if ($paused.Count -and ($quick -ge 4 -or $active.Count -lt 2) -and $settled) {
            $null = [Tbf.Crowd]::NtResumeProcess($paused[0].Process.Handle)
            $paused[0].Paused = $false
            $lastStart = Get-Date
        } elseif ($queue.Count -and -not $paused.Count -and $running.Count -lt $Jobs -and ($active.Count -lt 2 -or ($quick -ge 2 -and $settled))) {
            $running += Start-Run $queue[0]
            $queue.RemoveAt(0)
            $lastStart = Get-Date
        } elseif ($slow -ge 5 -and ((Get-Date) - $lastPause).TotalSeconds -gt 8) {
            # Not one that another program is reading: that would be about a panel that does not answer. Nor one that is told of
            # drags: twice it lost its Ctrl+Z in the very round that was paused, though a pause alone does not do that.
            $newest = $active | Where-Object { $_.Run[0] -notmatch '(reader|drop)$' } | Select-Object -Last 1
            if ($newest -and $active.Count -gt 2) {
                $null = [Tbf.Crowd]::NtSuspendProcess($newest.Process.Handle)
                $newest.Paused = $true
                $lastPause = Get-Date
            }
        }
        $most = [math]::Max($most, $active.Count)
        Start-Sleep -Milliseconds 300
        $done = @($running | Where-Object { $_.Process.HasExited })
        $running = @($running | Where-Object { $done -notcontains $_ })
        foreach ($job in $done) {
            $result = Complete-Run $job
            if ($result -is [string]) { $running += Start-Run $job.Run $true } elseif (-not $result) { $wrong++ }
        }
    }
} finally {
    $env:TBF_TEST_LEAK = $null
    foreach ($job in $running) { if (-not $job.Process.HasExited) { $job.Process.Kill() } }  # stopped early
}
# The panel must also still show what it holds, which no count of blocks can say.
$pictures = Join-Path $root "$From\pictures.exe"
if ($all -and -not $NoPictures -and (Test-Path $pictures)) {
    Copy-Item $pictures $work -Force
    $data = Join-Path $work 'data-pictures'
    & (Join-Path $PSScriptRoot 'make-testdata.ps1') -out $data -Program (Join-Path $work 'noop.exe') | Out-Null
    $log = Join-Path $logs 'pictures.log'
    & (Join-Path $work 'pictures.exe') (Join-Path $work 'TbfShell.dll') $data *> $log
    $verdict = if ($LASTEXITCODE -eq 0) { 'pass' } else { $wrong++; 'NOT AS IT SHOULD LOOK' }
    $summary = "{0,-20} {1}" -f 'pictures', $verdict
    $summary
    Add-Content (Join-Path $logs 'summary.txt') $summary

    # The same after its graphics have been made again for other colours (only the test DLL can be
    # told to change them).
    $log = Join-Path $logs 'pictures-themes.log'
    & (Join-Path $work 'pictures.exe') (Join-Path $work 'TbfShellTest_d.dll') $data --themes *> $log
    $verdict = if ($LASTEXITCODE -eq 0) { 'pass' } else { $wrong++; 'NOT AS IT SHOULD LOOK' }
    $summary = "{0,-20} {1}" -f 'pictures-themes', $verdict
    $summary
    Add-Content (Join-Path $logs 'summary.txt') $summary

    # Its graphics lost, once and for good: it recovers, or steps aside without a trace.
    $log = Join-Path $logs 'pictures-recover.log'
    & (Join-Path $work 'pictures.exe') (Join-Path $work 'TbfShellTest_d.dll') $data --recover *> $log
    $verdict = if ($LASTEXITCODE -eq 0) { 'pass' } else { $wrong++; 'NOT AS IT SHOULD BE' }
    $summary = "{0,-20} {1}" -f 'pictures-recover', $verdict
    $summary
    Add-Content (Join-Path $logs 'summary.txt') $summary

    # And with animation effects off: all of it there at once.
    $log = Join-Path $logs 'pictures-still.log'
    & (Join-Path $work 'pictures.exe') (Join-Path $work 'TbfShellTest_d.dll') $data --still *> $log
    $verdict = if ($LASTEXITCODE -eq 0) { 'pass' } else { $wrong++; 'NOT AS IT SHOULD LOOK' }
    $env:TBF_TEST_STILL = $null
    $summary = "{0,-20} {1}" -f 'pictures-still', $verdict
    $summary
    Add-Content (Join-Path $logs 'summary.txt') $summary
}
"took {0:N1} minutes" -f ((Get-Date) - $began).TotalMinutes
"runs that did not do what they should: $wrong"
exit $wrong
