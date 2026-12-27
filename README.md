# Taskbar Folders

Folders you can pin to the taskbar of Windows 11 and [Windows 10](#on-windows-10). Clicking one opens a panel beside it, in
the style of a macOS Dock folder: a grid of icons with their names, folders inside folders, a back button, a
scrollbar or pages when there is too much to fit. A folder can also show what is in a directory at the
moment, such as Downloads; typing finds anything in the folder, however deep; and apps and files are dragged
straight into an open folder, and out of it again.
It works from the Dock of [RustyFiles](#with-rustyfiles) too, and takes on the look of a taskbar
[styled with Windhawk](#on-a-styled-taskbar).
In English and Arabic, and [open to other languages](languages/README.md).

![A folder opens from the taskbar, a folder inside it opens in the same panel, typing finds a program inside it, a middle
click opens everything in a folder at once, the pointer on a program shows its windows, an app is dragged from the desktop
into the folder, an icon is moved to another place, and one is dragged out and put back with Undo](docs/taskbar-folders.webp)

**[Download](https://github.com/BraveH/TaskbarFolders/releases/latest)** ·
[Watch the trailer](https://amrothabet.com/products/taskbar-folders/#film) ·
[Try it in your browser](https://amrothabet.com/products/taskbar-folders/)

(The taskbar and the apps in these pictures are drawn for them; the panel and the settings window are
the program's own.)

It runs inside File Explorer itself. There is no background program: a small loader puts one DLL
into explorer and exits. When you choose something in a panel, explorer hands it to `TbfOpen.exe`,
which starts it and ends at once, so that nothing from starting programs stays behind in explorer.
(With the Dock of RustyFiles there is one: see [below](#with-rustyfiles).)

## Requirements

- An Intel or AMD (x64) processor. It cannot work on Windows on Arm, and the installer says so.
- Windows 11. Built and run on 23H2 (build 22631), and tried on a fresh 24H2 as it first came out (build 26100.1742) and
  on a fresh 26H2 (build 26300). The DLLs of 25H2 have been checked for what the program needs, but it has not been run on it.
- Or Windows 10, version 1607 (build 14393) or later; .NET 10 does not run on older ones. Tried on 22H2 (build 19045). For
  the versions before that the files of nearly every build have been checked for what the program needs, but it has not been
  run on them. [More](#on-windows-10)
- The [.NET 10 Desktop Runtime](https://dotnet.microsoft.com/download/dotnet/10.0) (x64), for the
  settings window. The setup program installs it if it is missing.

## Compatibility

Taskbar Folders is made to work together with these. None is needed, and with each there is nothing to set up:

| | What it is | Together |
|---|---|---|
| [Windows 11 Taskbar Styler](https://windhawk.net/mods/windows-11-taskbar-styler) | a mod for Windhawk that gives the taskbar another look | the folders take on the style you chose: the panel its colours, frame and corners, and a folder with an open program is marked as the style marks running programs. [More](#on-a-styled-taskbar) |
| [RustyFiles](https://github.com/gelenmedya/rustyfiles) | a file manager with a taskbar of its own, the Dock | your folders are on the Dock too, and look and behave as things do there. [More](#with-rustyfiles) |
| [StartAllBack](https://www.startallback.com/) | a classic taskbar and start menu | the folders open from its taskbar as they do from Windows' own: see [Beside StartAllBack](#beside-startallback) |
| [Arke](https://github.com/Koimsurai/Arke), and other file managers | in place of File Explorer | directories open in it, if Windows opens them with it or you choose it. [More](#another-file-manager) |

All are the work of other people, who have no part in this one. Tried with version 1.11.2 of the mod, with RustyFiles 1.3.3, with StartAllBack 3.9.30 and with Arke 0.15.0.

## Installing

Download `TaskbarFolders-<version>-x64-setup.exe` from the
[releases page](https://github.com/BraveH/TaskbarFolders/releases) and run it. It installs for you
alone, in `%LOCALAPPDATA%\Programs\TaskbarFolders`, without administrator rights. If the computer
has no .NET 10 Desktop Runtime, it first downloads Microsoft's installer for it (about 57 MB) and
runs that, for which Windows asks an administrator. The setup program is not code-signed, so Windows
SmartScreen may stop it the first time (**More info**, **Run anyway**); the release lists its
SHA-256. Where Windows' **Smart App Control** is on, it blocks unsigned programs with no way round.

The release also carries the plain installer, `TaskbarFolders-<version>-x64.msi`, which updates use.
It is the same program without the .NET step, and says so if .NET is missing.

There is nothing to switch on: folders work for as long as it is installed. It loads into the
taskbar at once and at every sign-in. It knows nearly every build of Windows 10 and 11 there was when it was released; after a
later update that changes the taskbar or its right-click list it downloads the matching symbol files from Microsoft so that
both keep working.

To update, choose **Update** when the settings window says a newer version is available (see
*Updates*), or run the newer installer yourself. Nothing needs closing first: the installer closes
the settings window, which saves as it goes, and takes the panel out of explorer and back in.
Explorer is not restarted. When you update from 1.6.4 or older, explorer may still hold the old panel's
file, because a program that reads the screen has looked at a panel. The new one is then loaded beside
it under another name (`TbfShell-2.dll`) until you next sign in; the old one has stopped by then and does
nothing. Newer panels let go of their file themselves.

To remove it, uninstall **Taskbar Folders** in Windows' *Installed apps*. That takes the folders off
the taskbar, the panel out of explorer, and the files and sign-in entry away. Your folders stay in
`%LOCALAPPDATA%\TaskbarFolders` for a later install; delete that directory to be rid of them.

Unattended: `TaskbarFolders-<version>-x64-setup.exe /quiet` to install (on a computer without
.NET 10 it still needs an administrator), or with .NET already there
`msiexec /i TaskbarFolders-<version>-x64.msi /qn`, and `/x` to uninstall.

## Building from source

You need:

- Windows 11 x64.
- Visual Studio 2022 or newer (or the Build Tools) with **Desktop development with C++**: the MSVC
  x64 compiler and a Windows SDK.
- The [.NET SDK](https://dotnet.microsoft.com/download) 10 or newer.
- [PowerShell 7](https://learn.microsoft.com/powershell/scripting/install/installing-powershell-on-windows)
  (`pwsh`).
- For the installers only, [WiX](https://wixtoolset.org) 5 and three of its extensions:

  ```powershell
  dotnet tool install --global wix --version 5.0.2
  ```

  ```powershell
  wix extension add --global WixToolset.UI.wixext/5.0.2
  ```

  ```powershell
  wix extension add --global WixToolset.BootstrapperApplications.wixext/5.0.2
  ```

  ```powershell
  wix extension add --global WixToolset.Netfx.wixext/5.0.2
  ```

Then, in PowerShell 7:

```powershell
git clone https://github.com/BraveH/TaskbarFolders.git
```

```powershell
cd TaskbarFolders
```

Fetch the public symbols for this computer's `Taskbar.dll` from Microsoft. The build reads from them
where the one thing it changes is. This is needed once, and again after a Windows update that
changes that DLL:

```powershell
.\tools\Get-Symbols.ps1
```

Build the DLL, the programs, the tests and the settings window into `build\`:

```powershell
.\build.ps1 -NoInstall
```

Make the installer and the setup program, `TaskbarFolders-<version>-x64.msi` and
`TaskbarFolders-<version>-x64-setup.exe` in `build\setup\`:

```powershell
.\installer\make-installer.ps1
```

Without `-NoInstall`, `build.ps1` also copies the product to `dist\`, to run it from there:
`dist\TbfSettings.exe` is the settings window and `dist\TbfLoader.exe` loads the panel. A DLL that
is loaded cannot be replaced, so run `dist\TbfLoader.exe --unload` before building again. If
PowerShell refuses to run the scripts, `Set-ExecutionPolicy -Scope Process Bypass` allows them for
that window. Security software sometimes removes a program moments after it is built; `build.ps1`
says so when it happens.

## Using it

![The settings window: the folders on the left, what is in one of them in the middle, and how it looks
and behaves on the right](docs/settings.png)

| To | Do |
|---|---|
| Make and edit folders | open **Taskbar Folders Settings** from the Start menu |
| Add to a folder | drag programs, shortcuts, files, directories, Store apps (from the Start menu's app list) or web addresses into the window, or [straight into the folder on the taskbar](#dragging-things-in-and-out), or use **Add** |
| Rearrange | drag tiles to reorder them, or onto a folder (in the page or the side list) to move them into it |
| Give something a picture | drag an image onto its tile, or choose one under **Icon**: a picture, or a program or library (`shell32.dll`, say), which then shows all its icons to choose from |
| Bring over App Group's groups | **Import from App Group…** (as folders of their own, or inside one folder) |
| Put a folder on the taskbar | nothing to do: every folder at the top of the list is pinned there by itself |
| Take one off | unpin it on the taskbar, or right-click it in the list and choose **Unpin from taskbar** (it is kept, dimmed, and **Pin to taskbar** puts it back) |
| Rename, reorder or nest folders | in the side list: right-click a folder, or drag it above, below or into another; the taskbar follows |

Explorer itself makes the pins, and you are not asked: on Windows 10 and up to Windows 11 23H2 through its list of pins, and from 24H2 on
with its own command **Pin to taskbar**, since the list makes no new ones there. Only if no pin comes of it, `TbfOpen.exe`
takes on the folder's identity for a moment and has Windows ask you, which it can from KB5074105 of January 2026 on
(builds 26100.7705 and 26200.7705). A folder whose name or
picture changes gets its pin replaced in place, on any version without a question, under a new identity: Windows holds a button's name by
its identity for as long as Explorer runs. Any change to the taskbar's pins (by this or by anything
else) leaves a few KB behind in Explorer until it restarts; that is Windows' own code, and folders only
change a pin when you change a folder. On 24H2 as it first came out, Windows' command for a new pin leaves another 32 bytes or so
for each pin there is; on 26H2 it leaves none, and builds between them have not been measured.

In the panel: click an icon to open it, click a folder to step in, the arrow at the top left (or
Backspace) to go back, Esc or a click anywhere else to close. Arrows move, Enter opens,
Ctrl+Shift+Enter opens as administrator.

**Finding things.** Type, and the panel shows what matches in the folder it shows and in the folders
inside that, at any depth, with where each is; Enter opens the first. The first letters of the words do
too: *vsc* finds Visual Studio Code. The glass beside the cog, or Ctrl+F, starts the same. In a live
folder, such as Downloads, every file in the directory and in the directories inside it is looked at, not
only those that are shown; in a large one the results come as they are found.

**The cog** at the top right opens the settings window at the folder that is shown, however deep it is.

**The pin** beside it keeps the panel open while you do something else, until you press it again, press Esc or click the
folder's button.

**Changing the folders.** Hold **Ctrl** and drag an icon: to another place, onto a folder to put it in,
onto the way back at the top left to put it in the folder above, or out of the panel to remove it. Without Ctrl nothing
can be moved by accident. With the keyboard, Ctrl and the arrows move what is selected, F2 renames it, Ctrl+Delete
removes it and Ctrl+Z puts it back. Ctrl+right-click (or Shift+right-click) has **Rename** and **Remove
from the folder**, and what was removed can be put back with **Undo** for a moment. The settings window,
if it is open, follows.

**Opening everything in a folder.** Click it with the middle button, or press Ctrl+Enter on it, or choose
**Open everything in it…** in its right-click menu. A folder on the taskbar has that in the list a right-click on its
button brings up as well. The panel first shows what would start and asks.
**Don't ask again for this folder** is for that folder only; **Ask first**, on the folder's page in the
settings window, brings the question back. Folders inside it stay closed.

The panel counts as part of the taskbar: while it is open an auto-hiding taskbar stays up. It is
light or dark as Windows' taskbar is, and takes Windows' accent colour; with one of Windows' contrast
themes it takes the theme's colours. With *Animation effects*
switched off (Settings, *Accessibility*, *Visual effects*) nothing in it moves or fades: it opens,
closes, steps into folders and turns pages at once.

The panel's point stays on the folder's button. When the taskbar moves it (a window opens,
say), the point goes after it, as far as the panel's edge; the panel itself stays where it is. Finding
the button is done from outside explorer, by `TbfOpen.exe`, which runs for as long as the panel is
open.

## Dragging things in and out

Drag an app, a file, a directory or a link from a browser onto a folder's button on the taskbar and hold it there for
half a second. The folder opens, a bar shows where the thing would go, and you let go of it there. Hold it on a folder in
the panel to step in, on the way back to step out, or at the edge to turn the page or scroll. **Undo** takes it out again.
Any number of things can be dragged at once.

- From the desktop, File Explorer, the Start menu's pinned apps and its app list, and web browsers.
- A **live folder** gets the file itself, moved or copied as File Explorer would do it: Ctrl copies, Shift moves, and the
  right mouse button asks. Windows shows how it is getting on and asks before it replaces anything, as ever.
- To take something out, hold Ctrl and drag it out of the panel. Only the folder's entry goes, never the program or the
  file. (In a live folder a file is dragged out without Ctrl, and what you drop it on gets a copy.)
- With the panel kept open (the pin at the top right) you can drag things in one after the other.

While the Start menu is open the panel opens beside it, as Windows lets nothing be in front of that. Where there is no
room beside it, on a screen of 1024 × 768, say, add the app in the settings window.

On Windows 10 you can let go on the folder's button as well, once the folder is open.

A small helper, `TbfOpen.exe`, is what things are dropped on, from the moment they are dragged over the taskbar until
they are in the folder. Nothing of what you drag is read inside Explorer.

## How big, and what when it does not fit

On each folder's page in the settings window:

- **Size of the panel**: up to a share of the screen's width and height (the default; the shares
  are in Settings), or rows × columns. That is the most the panel shows at once; with **Always exactly this size**
  every page has just so many places, and those without an item stay empty.
- **Filling order**: where the first item goes, and which way the others follow it. Choose the arrow that goes the way you
  want: along the rows or down the columns, from any of the four corners. With **Back and forth** every other row or
  column runs the other way. An order that begins at the bottom opens there, and scrolls up.

A folder inside another has the same size and order as that one, unless you choose its own.

- **When it doesn't all fit**: scroll, or pages. This is set on the folder on the taskbar and holds for every folder opened
  from it. Pages turn with the mouse wheel, a touchpad swipe, dragging, the dots below, the arrow keys or Page Up and
  Page Down.

## Live folders

A folder can show a directory instead of what you put in it: its newest files first (or by name), each
with its picture and time. Choose **Downloads, live**, **Screenshots, live** or **Another directory,
live…** in the File or Add menu, or switch a folder under **What is in it**. Click a file to open it, or
drag it out of the panel into a mail, a browser or another directory, which gets a copy. A directory
among the files opens in the panel in the same way. Typing finds any file in the directory, shown or not,
and in the directories inside it.

**How many files it shows**, on the folder's page in the settings window, is a number from 1 to 200 (23 unless you
change it). When there are more, the last icon, **Open in File Explorer**, says how many, and opens the whole
directory, in [another file manager](#another-file-manager) if you use one.

The directory is read each time the folder opens, and never watched. `TbfOpen.exe` reads it and has
Windows make the files' pictures, so that a slow disk, and the code of other programs that draws those
pictures, stay out of explorer.

## A folder's icon

On its taskbar pin and inside another folder, a folder shows a picture made from the first four
things in it, remade whenever the settings window saves a change to them. Each folder can instead be
set (select it, under **Icon**) to a plain folder, a picture of your own, or the initials of its
name. A picture of your own can be any one of the icons in a program or library (`.exe`, `.dll`, `.icl`,
`.cpl`, `.ocx`, `.scr`), and so can the icon of anything in a folder. A folder's icon is kept with all the
sizes it was drawn in, so on the taskbar it is as sharp as the program's own.

An **overlay** keeps a folder from being taken for an app: a small folder, an arrow or a grid in the corner
of its icon, a frame around it, or a tile behind it. All but the small folder come in any colour, and the frame
and the tile with a line as wide as you like. There is none unless you choose one, under **Settings › Folder
icons** for all folders. A folder can have another one, or none: select it, and see **Overlay** under its icon.

## In the panel

Programs behave as their taskbar buttons do, **whether or not they are pinned to the taskbar**.
A folder never pins anything:

- A bar under an icon means the program has a window open. A folder has one when anything in it does,
  at any depth, and so has the folder's own button on the taskbar. **Bar for open programs**, on the folder's
  page in the settings window, makes that only for programs directly in it, folder by folder. (**Settings › Open
  programs** turns the bars under folders off altogether.)
- Resting the pointer on it shows its windows above it. Click one to go to it, or close it there.
- Right-click opens the taskbar's own list for it, right on the icon: the program's tasks and
  recent files, pin or unpin, end task, close window.
- **Shift** or **Ctrl**+right-click opens the plain menu: open, run as administrator, open the file's
  location, rename, remove, edit folder. A right-click on a folder or on the panel's background gives this menu too. **Edit
  folder…** opens the settings window at that very folder, however deep, with the item picked, and for the folder that is shown the cog does the same. The list Windows shows
  for a right-click on a folder's own button has **Open everything in it…** and **Edit folder…** too.

The folder asks Windows the same questions the taskbar does: what each program is filed under, and
which open windows belong to it. So a closed program's list has its recent files, and a launcher
(Blender's, say) counts the windows of the program it starts. The list and these answers come from
interfaces Windows does not publish. Each is asked for by its ID, and where the list's functions are
is looked up by name for the Windows DLL on your computer (see *Windows updates*). If any of that
does not fit, matching goes by what windows and shortcuts say of themselves and right-click gives the
plain menu, as it also does for items that are not programs. A click on an icon always starts the
program, even if it is already running.

## Another file manager

**Settings › File manager** says what directories open in: those in your folders, the last icon of a live folder, and
**Open file location**. As it comes, that is whatever Windows opens them with, and File Explorer for a file's location.

Those of these that are on your computer are offered there, and know what to do:

| | A directory | A file, in its directory |
|---|---|---|
| [Arke](https://github.com/Koimsurai/Arke), [Double Commander](https://doublecmd.github.io/) | in a new tab | with the file selected |
| [RustyFiles](https://github.com/gelenmedya/rustyfiles), [Files](https://files.community/), [XYplorer](https://www.xyplorer.com/), [Explorer++](https://explorerplusplus.com/) | as it opens one | with the file selected |
| [Total Commander](https://www.ghisler.com/), [Directory Opus](https://www.gpsoft.com.au/) | in a new tab | the directory only |

**Another program…** takes any other: it is started with the path, and there are two lines for what else it wants, where
`%1` stands for the path. If the program is gone or does not start, Windows opens the directory as before. Places that are
no directory on a disk, such as the Recycle Bin, always open as Windows has it. Tried with Arke 0.15.0; the others go by
their documentation or source.

## With RustyFiles

![The folder Create, opened on the Dock of RustyFiles](docs/rustyfiles-dock.webp)

[RustyFiles](https://github.com/gelenmedya/rustyfiles) is a file manager with a taskbar of its own, the Dock.
If it is on your computer, your folders are on the Dock as they are on Windows' taskbar, with nothing to set up.

How a folder looks and what it does goes by where you open it:

| | From the Dock | From Windows' taskbar |
|---|---|---|
| The panel | at the folder's icon on the Dock, on whichever edge and screen that is, in the Dock's colours and shape | at its button, as Windows' taskbar looks |
| Right-click lists and the pictures of open windows | as the Dock has them | Windows' own list, and pictures as on Windows' taskbar |
| Directories and *Open file location* | open in RustyFiles | open in File Explorer, or [what you chose](#another-file-manager) |

On the Dock a folder also has the mark under its icon while something in it is open, a second click closes it,
and files dropped on its icon go into the folder. (Holding something on the icon to have the folder open is for Windows'
taskbar only.)

The Dock shows what is on Windows' taskbar until you change something on it. From then on it has a list of its
own, and the folders are kept in that: a folder that you add, rename or give another picture is so on the Dock as
well, and one that you take off the Dock stays off. **Settings › RustyFiles Dock** turns this off; nothing else in the
Dock's list is touched.

For a folder to open as fast as it is clicked, and to have its mark, a small helper (`TbfLoader.exe --dock`)
runs for as long as the Dock does. Without RustyFiles it does not run.

What is not as on the Dock: the panel has a plain background where the Dock's glass blurs what is behind it, and the
lists leave out the rows for moving a window to another screen. A Dock that hides by itself does so while a folder is
open too; the folder stays. The folders need Explorer to be running, so they do
not open in a RustyFiles set up to do without it. Tried with RustyFiles 1.3.3.

## On Windows 10

![The folder Create open above its button on the taskbar of Windows 10: a square dark panel with eight icons, and the line of Windows 10 under the button](docs/windows-10.png)

It is the same program, and there is nothing to set up. The folders go by Windows 10 there:

- The panel, its menus and the pictures of open windows are square, in Windows 10's font and the colours of its taskbar: dark,
  light, or your accent colour.
- A folder with something open has the line under its button that Windows 10 draws under open programs, in the same place,
  size and colour, on whichever edge of the screen the taskbar is. In a full taskbar it goes with the button from row to row.
- The taskbar can be at any of the four edges, have small buttons or hide by itself.

What is different:

- Windows 10 puts a file that is let go on a button in the list of that button's right-click. On a folder's button that is so
  only until the folder has opened, after half a second; from then on the file goes into the folder.
- An app that is dragged along the taskbar has Windows 10 open a gap for it. Hold it still in front of the folder and the
  folder opens.
- Before version 1809 a right-click on a program in the panel gives the plain menu, as there is no list to be had there.

Tried on 22H2 (build 19045.2006), at 100 % and 150 %. For the versions from 1607 to 21H2 only their files have been checked:
if something is not right on yours, [an issue](https://github.com/BraveH/TaskbarFolders/issues) with
[the detailed log](#the-detailed-log) helps.

## Beside StartAllBack

StartAllBack puts a classic taskbar of its own in the place of Windows'. There nothing is hooked: the taskbar starts what the
pin points at, and that has the folder opened. So it takes a moment longer than from Windows' own taskbar, there are no
bars under folders with something open, and a folder does not open when something is held on its button: let go of it there
and it goes into the folder, or keep the panel open first and drag it where you want it. Everything else is the same: a second click closes the folder, a click on another
opens that one, pins come and go with the folders, and a right-click has **Open everything in it…** and **Edit folder…**. With *Use enhanced classic
taskbar* turned off in StartAllBack, it is Windows' taskbar again and everything works as ever.

This goes for any program that does the same, but only StartAllBack has been tried.

## On a styled taskbar

With the Windhawk mod [Windows 11 Taskbar Styler](https://windhawk.net/mods/windows-11-taskbar-styler) the folders
follow the look you gave the taskbar, by one of its themes or by rules of your own. There is nothing to set up, and the
panel takes another theme up at the next click:

- the panel, its right-click menu and the pictures of open windows have the colour of the bar, or of the islands the
  buttons and the clock stand on where there is no bar, with dark or light writing to go with it; and the bar's
  frame and corners
- what is under the pointer in the panel is as round as the taskbar's buttons
- a folder with an open program looks on the taskbar as any running program does in that theme, whether that is a bar, a
  plate behind the icon, a frame or a glow: Windows itself is told that the folder's button is running, and draws it
- open programs inside the panel are marked in the same way, by a bar, a plate or a frame in the theme's colours
- above a taskbar that stands free, the panel does too

It is read off the taskbar's elements at each click, and every four seconds while a folder has something open, in about
2 ms; nothing here knows any theme by name. Where a
theme leaves something as Windows has it, so does the panel. Contrast themes come first, as ever.

Glass, blur and pictures are not copied: in their place the panel has one plain colour, the one the taskbar shows at
that moment. (Opened with a key while the taskbar is hidden, there is nothing to look at, and it is the theme's own
colour as near as can be told.) In the panel a plate has one plain colour too, and where a theme has no mark at all, or
one that could not be seen there, it is Windows' bar. With **Combine taskbar buttons and hide labels** set to anything but
*Always*, the folder's button is not told that it runs, because Windows would then write the folder's name beside it: there
the mark is a bar put on the icon, in the theme's colour and shape.

Tried with version 1.11.2 of the mod on Windows 11 23H2 and 26H2, with every one of its styles but TaskbarToStatusbar, which
hides all the taskbar's buttons and so the folders too: [pictures of all of them](docs/STYLES.md). It has not been run on
24H2 and 25H2: there only the taskbar's files have been checked, and have what this needs.

## Taskbars on other sides

The panel opens away from the taskbar, wherever that is: down from one at the top, sideways from one at
the left or right, with its point on the folder's button. (Tried at all four edges on Windows 10. Windows 11 23H2 only has a
taskbar at the bottom, so there the other sides have been tried with a stand-in.)

## Screen readers

Narrator and others can read the panel: the folder's name and how many things are in it, each item with
its place, whether it is a folder and whether it is open, the buttons, and the question before everything
in a folder is opened. What the arrows land on is said, and so is what has been moved, renamed, removed
or put back.

## Languages

English and Arabic. It speaks Windows' language if it can; **Settings › Language** chooses another. In
Arabic the panel and the settings window run from right to left. The installer is in English.

Translations are welcome. A language is one file, `languages\<code>.json`, which says everything about it: its
name, whether it is written from right to left, how it counts, and each text beside its English. Adding one
changes no code, and [languages/README.md](languages/README.md) says how it goes.

## If it stops

There is no off switch; to stop it, uninstall it. It does stop itself in one case: if explorer ends
shortly after the panel loads three times in a row, so that a fault can never keep Windows from
starting properly. A folder pin then shows an ordinary menu of the folder with **Try again**, and
the settings window shows **Repair**; both do what `TbfLoader.exe --repair` does.

The same goes for a panel that can no longer draw, or that has failed three times since explorer
started: it steps aside, and a repair loads it afresh.

`TbfLoader.exe --unload` takes it out of explorer until the next sign-in or click.

## If a folder cannot be pinned

The settings window says why, and what to do. What it can be:

- **Security software** keeps the program from its own files. Allow both of its directories:
  `%LOCALAPPDATA%\Programs\TaskbarFolders`, where the program is, and `%LOCALAPPDATA%\TaskbarFolders`, where your folders
  are. Allowing only the first is not enough.
- **The computer's rules** do not let anybody pin to the taskbar, as on some computers of a company or a school.
- **Another copy** of the program is in Explorer. The settings window puts its own there and tries again.
- **You said no to Windows.** You are not asked as a rule. Only if Explorer makes no pin, Windows 11 24H2 and later may ask you
  at the edge of the screen, and you choose **Yes**. If you say no, the folder stays in the settings window without a pin, and
  its pin button tries again. By hand it works too: type the folder's name in Start and choose **Pin to taskbar** beside it.
- Windows itself refuses. **Show the shortcut** then opens the place with the folder's shortcut; right-click it and choose
  **Pin to taskbar** (on Windows 11 under **Show more options**).

If that does not help, switch on **Settings › Help with a problem › Keep a detailed log**, try again, and put the file it
shows into an [issue](https://github.com/BraveH/TaskbarFolders/issues), after a look at what it says.

### The detailed log

It is off until you switch it on, there or with `TbfLoader.exe --log on` (and `off`), and works at once. It is
`TaskbarFolders-log.txt` in `%LOCALAPPDATA%\TaskbarFolders`; at 4 MB it becomes `TaskbarFolders-log-older.txt` and a new one
begins. In it are what the program does and what fails, step by step, the versions of Windows and of the program's files, the
names of the security programs Windows knows of, and the names and places of your folders and what is in them. Your
user directory is written as `%USERPROFILE%`. It stays on your computer: nothing sends it, and **Delete it** is beside the switch.

The setup program has a log of its own, in `%TEMP%`.

## Updates

The settings window asks GitHub for the latest release when it opens, and on **Help › Check for
updates**. The check on opening can be switched off in Settings. When there is a newer release it
says so, with an **Update** button; nothing is downloaded or installed until that is clicked. Then:

1. It downloads `TaskbarFolders-<version>-x64.msi` from that release into
   `%LOCALAPPDATA%\TaskbarFolders\updates`. The address is built from the release's tag, not taken
   from GitHub's answer.
2. It checks the file against the SHA-256 the release publishes (GitHub's digest of the file, or
   else the release's `SHA256SUMS.txt`), and that it is a Taskbar Folders installer of that version.
   A release with no checksum, or a file that does not match, is not installed.
3. It starts the installer with a progress bar and no restart, through `cmd.exe` from Windows,
   which waits for it outside the install folder, then opens the settings window again. The settings
   window closes meanwhile, since the installer replaces it.
4. Opened again, the settings window says whether the new version is in place, or, if it is not,
   where the installer's log is, with **Try again**.

This is how [PhotoCraft](https://github.com/storytold/photocraft) updates an installed copy,
including its publisher check: a copy that is code-signed installs only an installer signed by the
same publisher. These builds are not signed yet, so until they are, the checksum is the check. A
copy that the installer did not put
in `%LOCALAPPDATA%\Programs\TaskbarFolders` (a build folder, for instance) opens the release's page
instead. `tests\updates.ps1` tries all of this against a stand-in for GitHub on this computer.

## Data

`%LOCALAPPDATA%\TaskbarFolders`: `config.json`, `icons\`, `pins\`, `live\`, `undo.json`, `shell.log`, `state\`, if you switched it on
the [detailed log](#the-detailed-log),
`targets.tsv` (what the taskbar files each item under), `jump\` (a shortcut for each program named by
its path, so that the right-click list can name and pin it), with RustyFiles `dock.json` (which folders its Dock
has had) and `entries\` (the recent files of a program whose list is open, cleared after a week) and, after a Windows update,
`offsets.txt`, `jump.txt` and `look.txt`.

Your folders are all in `config.json`. It is written whole or not at all, and there are copies of it:
`config.bak.json`, the one before, and in `backups\` the first of each day and any that another
program had changed, the last twenty. If the file is damaged or gone, the settings window reads the
newest copy that it can, says so, and keeps the damaged one. Only one settings window opens at a time.

## Windows updates

The DLL changes one entry in one table inside Windows' `Taskbar.dll`, or on Windows 10 inside `explorer.exe`, which has the
taskbar there; so it has to know where that is. It knows for the `Taskbar.dll` it was built on. For nearly all others there
were when it was released, `TbfLoader` carries a table (`src\loader\places.txt`; for Windows 10 it has 253 of the 255 builds from
1607 on) and writes down what it says of this one (`offsets.txt` in the data
folder): that needs no internet. For one that is not in the table it fetches that file's public symbols from
Microsoft (the installer allows this, and says so before installing), works the places out, deletes the
symbols and loads; it does this at sign-in or on the next click on a folder. The DLL still checks that
the table holds what it expects, and otherwise leaves the taskbar alone. If Microsoft has not
published the symbols of an update yet, folders wait for them, and the settings window says that. (On Windows 10 they open
meanwhile, but a moment later, as [beside StartAllBack](#beside-startallback).) It also says when
Microsoft's server, `msdl.microsoft.com`, cannot be reached; the log then says what stood in the way.

The right-click list is drawn by another DLL, `windows.internal.shell.broker.dll`, which updates
replace on their own. Its places are built in for build 22631.6199 and in the same table for others; for a newer copy
`TbfLoader` looks each function up by its full name in that DLL's public symbols. They go to `jump.txt`, which
only `TbfOpen.exe` reads. Without it, right-click gives the plain menu and folders work as ever.
`TbfLoader --refresh-offsets` does both by hand.

Where the taskbar's elements are is worked out from the same symbols (`look.txt`): for the bars under the folders, which
are put on their icons, and for [the look of a styled taskbar](#on-a-styled-taskbar). Without `look.txt` the bars are small
windows over the taskbar, which follow the icons about a second late, and the panel looks as beside Windows' own.

While a file copy or move is open in File Explorer nothing is loaded into it, since a fault would end that too: the
loader waits for its end in the background.

This follows things that move, not things that change. An update can also change more than
addresses; then a newer build is needed.

Apart from that download, the settings window's check for a newer version and the download of one
you choose to install, nothing here goes on the network.

## Tests

| | |
|---|---|
| `build\unit.exe` | configuration reading, grid layout, changing and searching the folders, the words |
| `build\listcheck.exe` | the right-click list's places on this computer: sets each value and reads it back, showing nothing |
| `build\render.exe <data> <appId> out.png` | draws a folder to a picture, at any scale and screen size |
| `build\pictures.exe <dll> <data>` | what the panel shows once animations are over, and with `--recover` what it does when its graphics are lost; also the last steps of the leak matrix |
| `dotnet run --project tests\editor` | the settings window's code: that folders survive a crash, a damaged file and another program |
| `tools\Test-Languages.ps1` | what is wrong in a translation and what is still to do; `-Update` after the app's own texts have changed |
| `tests\run-leaktests.ps1` | the leak matrix, canaries included; about half an hour. Rows run side by side, as many as the computer bears without its mouse and windows getting slow; `-NoPictures` leaves the pictures of the test's own panel out |
| `tests\live-check.ps1 -Step click` | real clicks against the running taskbar |
| `tests\switch-check.ps1` | real clicks on two folders' pins, one ever sooner after the other: the second is the one that has to be open in the end |
| `tests\hands-check.ps1` | the right-click list on a program in a folder, and a file held over a folder's pin until it opens and then in it, after the Start menu has been open; the Start menu soon after a folder, and Windows with the folder's number; whether a taskbar that hides itself stays up, and who has the keyboard afterwards; nothing is chosen or dropped |
| `tests\live-check.ps1 -Step list -Into name -Items a,b` | the right-click list on those items |
| `tests\updates.ps1 -Installer <new msi> -Older <other msi>` | updating, against `tests\fake-github.py` on this computer: what is downloaded, what is refused and what the window says after; installs nothing. It builds its own test copy of the settings window |

The leak matrix is the gate for anything that goes into explorer: every run must pass, and each
deliberate "canary" leak must be caught. It judges the size of memory block that grew the most, not only the
total: a leak leaves blocks of the same size at every opening, so a hundred openings tell. For a small change, run the rows that execute what changed
and their canaries (`-Only pins,canary-pins`); before a release, run them all.

## Layout

`src\shell` the DLL (hook, panel, drawing) · `src\loader` · `src\open` what a pin points at ·
`editor` the settings window · `languages` what they say in others · `installer` · `tests` · `tools` symbols, offsets and releases.

## Releasing

Set the version in `VERSION` (the settings window, the installer and the tag all come from it). Run
`tools\Get-Places.ps1`, which adds the Windows builds that are new since the last release to `src\loader\places.txt`: it
finds them in [Winbindex](https://winbindex.m417z.com/), downloads the two files of each from Microsoft and has `TbfLoader`
work their places out. It keeps what it has downloaded, about 6 MB for each file, in `symbols\places`. Then build, run the leak matrix, then `tools\New-Release.ps1`. It makes the setup program, the installer
and their checksums from `build\` and prints the commands that publish them. Do not rebuild between the matrix and the
release: a rebuild makes different binaries. To build again and still release the ones tested, keep
`TbfShell.dll`, `TbfLoader.exe` and `TbfOpen.exe` somewhere and pass that folder as `-From`.

GitHub builds every push from a clean checkout and runs the checks that need no taskbar
(`.github\workflows\build.yml`), among them following the `Taskbar.dll` of the Windows it runs on.

Installed copies update themselves from what the release carries, so keep its shape: the tag
`v<version>`, and the files named as `New-Release.ps1` names them, of which updates need
`TaskbarFolders-<version>-x64.msi` and `SHA256SUMS.txt`. A release without them is offered as a page, not installed. The installer's
`UpgradeCode` must never change: the settings window checks a download for it.

## Security

What the program touches, what it trusts and how to report a problem: see [SECURITY.md](SECURITY.md).

## Licence

MIT: see `LICENSE`. The small signs in the lists opened from the Dock of RustyFiles are from
[Lucide](https://lucide.dev), under the ISC licence: see `src\shell\LICENSE-LUCIDE`.
