# Security

## Reporting a problem

Use **Report a vulnerability** on the repository's
[Security tab](https://github.com/BraveH/TaskbarFolders/security). If that button is not there, open
an issue asking for a private way to send details, and put no details in it. Fixes go into a new
release; only the latest release is supported.

## What the program does on your computer

It installs for one user, without administrator rights, into
`%LOCALAPPDATA%\Programs\TaskbarFolders`.

- `TbfLoader.exe` runs at sign-in and loads `TbfShell.dll` into File Explorer with the documented
  `SetWindowsHookEx` function, then exits.
- The DLL changes one entry in one table inside `Taskbar.dll`, or on Windows 10 inside `explorer.exe`, in memory only, so that
  clicking a folder's pin opens the folder. No Windows file is changed. It refuses if the entry is not what it
  expects, and stops loading after three crashes in a row. A fault in the panel's own code is
  contained: the panel closes, and after three it steps aside until it is repaired.
- Explorer draws the panel and makes the pins, and you are not asked to confirm each one: on Windows 10 and up to Windows 11 23H2 through its
  list of pins, from 24H2 on with its own command "Pin to taskbar". Only if no pin comes of it, Windows is asked to ask you,
  through its public `TaskbarManager`, and a no is kept to. Explorer is asked to pin only shortcuts that open one of your
  folders, and a folder you unpin stays unpinned.
- After that question the panel lets the settings window come to the front again. It does so only while the one in front is
  an unseen window of Explorer's own.
- While a program in a folder is open, the DLL tells the taskbar's button of that folder that it is running, inside Explorer,
  and Windows draws it as it does any running program. It changes nothing else of the button, and no other button. For that
  it reads the names of the taskbar's buttons, every four seconds while a folder has something open in it, and it sets the
  buttons back when it leaves. Where the taskbar shows labels, a small bar is put on the folder's icon instead: a drawing on
  the one place that Windows keeps on each of its elements for this, and only if nobody else has something there. Where it does not know the way to the icons, the bars are windows of its own inside the taskbar's window,
  which take no clicks, and `TbfOpen.exe` asks the taskbar where the buttons are, the way a screen reader does.
- Explorer never writes your settings. A change made in the panel is written by `TbfOpen.exe`, whole or
  not at all.
- For a live folder, `TbfOpen.exe` reads the names of the files in that one directory and has Windows make
  their pictures. Both are kept in `%LOCALAPPDATA%\TaskbarFolders\live` and go nowhere else.
- `shell.log` in `%LOCALAPPDATA%\TaskbarFolders` says in short what the DLL did. A detailed log is written only if you switch
  it on (**Settings › Help with a problem**). It names your folders, what is in them and where that is, the security programs
  Windows knows of and the versions of the files involved, with your user directory written as `%USERPROFILE%`. It
  stays on your computer; read it before you give it to anybody.
- There is no background service, no driver and no telemetry.

Only if [RustyFiles](https://github.com/gelenmedya/rustyfiles) is on the computer:

- `TbfLoader.exe --dock` runs for as long as the Dock of RustyFiles does. It is told by Windows when the mouse is
  pressed on the Dock (`SetWinEventHook`, for that one program), looks where the pointer is, and has an invisible window
  for each folder that is open or has something open in it, which is how the Dock knows to mark it. Nothing is
  loaded into RustyFiles, and it sees no keys but the ones held during such a click.
- The settings window writes the folders into RustyFiles' list of pins, `dock-pins.json`: whole or not at all, and
  nothing in it but the folders' own entries. A switch in Settings turns that off and takes them out.
- For the list of a program that is right-clicked in a folder opened from the Dock, `TbfOpen.exe` reads that
  program's recent and pinned files from where Windows keeps them. They are shown and go nowhere else.
- **End task** in that list ends the program's processes that have a window there, as the Dock's own does.

Only if the Windhawk mod Windows 11 Taskbar Styler has styled the taskbar:

- When a folder opens, and every four seconds while a folder has a bar for open programs, the DLL reads the places,
  colours and sizes of the taskbar's elements inside Explorer. It changes none of them for this, and does not touch Windhawk or
  the mod.
- Where the taskbar is see-through, its colour is taken from two rows of pixels of the taskbar itself, at its upper and
  lower edge, as they are on the screen at that moment. They become one colour, which `shell.log` on your computer
  names; the pixels are not kept, and nothing of this goes anywhere.

Security software may flag a program that loads a DLL into Explorer. That is what this one does, in
the way described here; all of it is in this repository.

## What goes on the network

| When | To | What |
|---|---|---|
| the settings window opens (can be switched off) | `api.github.com`, `github.com` | asks for the latest release |
| you click **Update** | `github.com` and the download servers it redirects to | the installer and its checksum |
| when the taskbar of this Windows is newer than the version of Taskbar Folders, and once if places are missing that an older version did not need | `msdl.microsoft.com` and the storage it redirects to | Microsoft's public symbol files |
| the setup program finds no .NET 10 | `builds.dotnet.microsoft.com` | Microsoft's .NET installer |

All of it is HTTPS. Nothing about you or your folders is sent.

## How downloads are checked

- **Updates:** the installer must match the SHA-256 the release publishes and be a Taskbar Folders
  installer of that version. A code-signed copy also requires the same publisher's signature.
- **.NET:** the setup program carries the SHA-512 of the Microsoft installer it fetches.
- **Symbols:** only a file that matches the Windows DLL on your computer exactly is read. It is
  deleted once the few places it is needed for have been written down.

## What it trusts, and its limits

- The program runs with your rights and reads its folders from your own `%LOCALAPPDATA%`. A program
  already running as you could change those files, including what a folder item starts. It could
  also do anything else you can, so Taskbar Folders does not try to defend against it. An item set
  to run as administrator still shows Windows' own prompt, which names the program.
- A sandboxed program on the computer could stop the panel from loading. It cannot make it do
  anything.
- **The releases are not code-signed yet.** The checksum shows that a file is the one in the
  release, not who built it. If the GitHub account that publishes releases were taken over, the
  checksum would not help.
- It has not had an independent security audit.

## How the binaries are built

The DLL, the loader and the pin program (the native code) have Control Flow Guard,
exception-handling continuation checks, CET shadow stack compatibility and address randomisation,
and load the DLLs they depend on only from System32. Anything that runs inside Explorer also has to
pass a leak test matrix before release.
