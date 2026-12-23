# Runs the leak test matrix on a copy of the built binaries, so that rebuilding does not disturb a
# run in progress. Canaries (a deliberate leak of one kind per open) must fail on their own line;
# everything else must pass. Exit code: the number of runs that did not do what they should.
#
# Runs go side by side, each in its own process with its own data and its own windows to look at, so
# the whole matrix takes about as long as its longest row. Keep it that way: what a run can detect
# depends on how often it opens the panel and on its limits, so make it quicker by waiting less or by
# running more side by side, never by doing or allowing less. (Most of a row's time is spent waiting
# for the screen: one row uses a few seconds of processor time in ten minutes.)
#
#   .\run-leaktests.ps1                  the whole matrix
#   .\run-leaktests.ps1 -Only canary*    some of it
#   .\run-leaktests.ps1 -From build\bank\<hash>    binaries kept from an earlier build
#   .\run-leaktests.ps1 -Info            also the runs that only report, and pass or fail nothing
#   .\run-leaktests.ps1 -Jobs 1          one at a time
#   .\run-leaktests.ps1 -NoPictures      without the picture checks, which show (off screen) and copy
#                                        the test's own panel
param([string[]]$Only = '*', [string]$From = 'build', [int]$Jobs = 16, [switch]$Info, [switch]$NoPictures)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$work = Join-Path $root 'build\leakrun'
$logs = Join-Path $work 'logs'
New-Item -ItemType Directory -Force $logs | Out-Null
foreach ($file in 'leaktest.exe', 'TbfShell.dll', 'TbfShellTest_d.dll', 'TbfControl.dll', 'TbfOpen.exe', 'noop.exe') {
    Copy-Item (Join-Path $root "$From\$file") $work -Force
}

# A load/unload run compares 600 rounds against a limit of about 212 blocks. With 300 (206) a leak of
# one block a load was once missed by 2: Windows retired idle threads partway, freeing about 100.
#
# Load/unload is measured with a host that has no graphics card driver in it (--software-host):
# NVIDIA's keeps a block or so for every thread that comes and goes, whoever makes it. The two
# "info" runs show that with the driver present, with the real DLL and with an empty one; they are
# reported, not passed or failed.
# name, DLL, cycles, load/unload rounds, options, canary kind (-1: info), the line a canary must fail on
$runs = @(
    @('cycles',          'TbfShell.dll',       2000, 0,   @('--paced'),                    0, ''),
    @('cycles-fast',     'TbfShell.dll',       4000, 0,   @(),                             0, ''),
    @('cycles-nav',      'TbfShell.dll',       1500, 0,   @('--nav'),                      0, ''),
    @('reloads',         'TbfShell.dll',       0,   1200, @('--software-host'),            0, ''),
    @('reloads-noopen',  'TbfShell.dll',       0,   1200, @('--software-host', '--no-open'), 0, ''),
    @('control-reloads', 'TbfControl.dll',     0,   1200, @('--software-host'),            0, ''),
    # Really starting a program, a new one every open: the panel hands it to TbfOpen.exe. The control
    # is the host starting the same programs with ShellExecute itself, which is what we keep out of
    # explorer; it is reported, not judged.
    @('launches',        'TbfShell.dll',       1000, 0,   @('--launch'),                   0, ''),
    @('launch-control',  'TbfShell.dll',       1000, 0,   @('--launch-control'),          -1, ''),
    @('driver-reloads',  'TbfShell.dll',       0,    300, @(),                            -1, ''),
    @('driver-control',  'TbfControl.dll',     0,    300, @(),                            -1, ''),
    @('debug',           'TbfShellTest_d.dll', 1000, 1200, @('--software-host', '--paced'), 0, ''),
    @('debug-nav',       'TbfShellTest_d.dll', 600,  0,   @('--nav'),                      0, ''),
    # Windows' colours change between every two openings, so the bubble's colours are redone each time.
    @('themes',          'TbfShellTest_d.dll', 600,  0,   @('--paced'),                    0, ''),
    # Everything made again at every opening, as after a lost device: our own part of that, in a host
    # with no graphics driver (which keeps blocks of its own for every device made).
    @('remake',          'TbfShellTest_d.dll', 600,  0,   @('--software-host', '--paced'), 0, ''),
    # A paged folder, turned every way there is: wheel, dots, dragging, keys, and closed mid-slide.
    @('pages',           'TbfShell.dll',       800,  0,   @('--pages'),                    0, ''),
    @('debug-pages',     'TbfShellTest_d.dll', 300,  0,   @('--pages'),                    0, ''),
    # Animation effects off (Settings > Accessibility > Visual effects): everything is at once, which
    # is a path of its own through the folder steps, the page turns and the window pictures.
    @('still-nav',       'TbfShellTest_d.dll', 600,  0,   @('--nav'),                      0, ''),
    @('still-pages',     'TbfShellTest_d.dll', 300,  0,   @('--pages'),                    0, ''),
    @('still-previews',  'TbfShellTest_d.dll', 600,  0,   @('--preview'),                  0, ''),
    # Showing an item's open windows: every open also lists the desktop's windows, of which the
    # host has two dozen of its own here.
    @('previews',        'TbfShell.dll',       1500, 0,   @('--preview'),                  0, ''),
    @('debug-previews',  'TbfShellTest_d.dll', 600,  0,   @('--preview'),                  0, ''),
    # Pins asked for, as the editor does: the folder is checked, the shortcut read and the taskbar's list
    # gone through. The test DLL stops short of changing it.
    @('pins',            'TbfShellTest_d.dll', 600,  0,   @('--pins'),                     0, ''),
    @('canary-pins',     'TbfShellTest_d.dll', 600,  0,   @('--pins'),                     11, 'heap blocks'),
    # The pin's button moving under an open folder, also during a step into a folder.
    @('follow',          'TbfShell.dll',       1000, 0,   @('--follow'),                   0, ''),
    @('still-follow',    'TbfShellTest_d.dll', 600,  0,   @('--follow'),                   0, ''),
    @('canary-follow',   'TbfShellTest_d.dll', 600,  0,   @('--follow'),                   12, 'heap blocks'),
    @('canary-preview',  'TbfShellTest_d.dll', 300,  0,   @('--preview'),                  9, 'window pictures left'),
    @('canary-identity', 'TbfShellTest_d.dll', 300,  0,   @('--preview'),                  10, 'heap blocks'),
    @('canary-surface',  'TbfShellTest_d.dll', 600,  0,   @('--paced'),                    1, 'GPU MB|private MB|heap'),
    @('canary-bytes',    'TbfShellTest_d.dll', 600,  0,   @('--paced'),                    2, 'heap blocks|own C\+\+ blocks'),
    @('canary-bitmap',   'TbfShellTest_d.dll', 600,  0,   @('--paced'),                    3, 'GPU MB|private MB|heap'),
    @('canary-handle',   'TbfShellTest_d.dll', 600,  0,   @('--paced'),                    4, 'handles'),
    # The load/unload path has its own warm-up and its own gate, so it needs canaries of its own:
    # 32 bytes and 16 KB outside the heaps, once per load.
    # Stepping into folders animates the panel; this one keeps an animation from every step.
    @('canary-animation', 'TbfShellTest_d.dll', 300, 0,   @('--nav'),                      8, 'heap blocks|own C\+\+ blocks'),
    @('canary-launch',   'TbfShellTest_d.dll', 1000, 0,   @('--launch'),                   6, 'heap blocks|own C\+\+ blocks'),
    @('canary-launch-handle', 'TbfShellTest_d.dll', 1000, 0, @('--launch'),                7, 'handles'),
    @('canary-reload-bytes', 'TbfShellTest_d.dll', 0, 1200, @('--software-host'),            2, 'heap blocks'),
    @('canary-reload-pages', 'TbfShellTest_d.dll', 0, 1200, @('--software-host'),            5, 'private MB')
)

# Longest first, so that no long run is left to the end on its own. The rest follow as listed.
$slowFirst = 'cycles-nav', 'pages', 'debug-nav', 'debug', 'cycles-fast', 'canary-launch-handle', 'launches', 'canary-launch',
             'still-nav', 'previews', 'follow', 'pins', 'canary-pins', 'canary-reload-pages', 'canary-reload-bytes', 'reloads',
             'debug-pages', 'cycles'

function Start-Run($run) {
    $name, $dll, $cycles, $rounds, $options, $canary, $line = $run
    # A fresh data directory: some runs rewrite config.json.
    $data = Join-Path $work "data-$name"
    $env:TBF_TEST_SOURCE = "-$name"  # inherited by the process, as below
    & (Join-Path $PSScriptRoot 'make-testdata.ps1') -out $data -Program (Join-Path $work 'noop.exe') | Out-Null
    $log = Join-Path $logs "$name.log"
    $arguments = @("`"$(Join-Path $work $dll)`"", "`"$data`"", $cycles, $rounds) + $options
    $env:TBF_TEST_LEAK = if ($canary -gt 0) { "$canary" } else { $null }  # inherited by the process
    $env:TBF_TEST_THEMES = if ($name -eq 'themes') { '1' } else { $null }
    $env:TBF_TEST_REMAKE = if ($name -eq 'remake') { '1' } else { $null }
    $env:TBF_TEST_STILL = if ($name -like 'still-*') { '1' } else { $null }
    $process = Start-Process (Join-Path $work 'leaktest.exe') -ArgumentList $arguments -RedirectStandardOutput $log -NoNewWindow -PassThru
    $null = $process.Handle  # or the exit code is lost
    $env:TBF_TEST_LEAK = $env:TBF_TEST_THEMES = $env:TBF_TEST_REMAKE = $env:TBF_TEST_STILL = $env:TBF_TEST_SOURCE = $null
    [pscustomobject]@{ Run = $run; Process = $process; Log = $log; Started = Get-Date }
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

$wrong = 0
$running = @()
$began = Get-Date
try {
    while ($queue.Count -or $running.Count) {
        while ($queue.Count -and $running.Count -lt $Jobs) {
            $running += Start-Run $queue[0]
            $queue.RemoveAt(0)
        }
        Start-Sleep -Milliseconds 500
        $done = @($running | Where-Object { $_.Process.HasExited })
        foreach ($job in $done) { if (-not (Complete-Run $job)) { $wrong++ } }
        $running = @($running | Where-Object { $done -notcontains $_ })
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
