# Explorer Extras

QTTabBar-style conveniences for File Explorer on Windows 11, built the native
way: an ordinary user-level process, no code injected into `explorer.exe`.

**[Download the latest release](https://github.com/aryehsilver/ExplorerExtras/releases/latest)** —
a single executable, no installer. Run it and it puts an icon in the
notification area and starts with Windows from then on.

| Feature | Status |
| --- | --- |
| Double-click empty space to go up a folder | Implemented |
| Hover a folder for a drill-down subfolder tip | Implemented |
| Hover a file for a preview, media included | Implemented |
| The same tip from a tab, an address bar crumb, or the navigation pane | Implemented |
| Drop files into a tip, springing folders open as you go | Implemented |
| Type to filter an open tip | Implemented |
| Recent folders in the tray, to get back to one you closed | Implemented |
| A settings window, in the shape of the Windows 11 one | Implemented |

## Subfolder tips

Rest the pointer on a folder in the file list and, after 400ms, a popup lists
what is inside it — folders first, then files, in Explorer's natural sort order,
with real shell icons. Hovering a folder row in the popup cascades another level;
clicking any row opens it. Moving away dismisses the chain after a short grace
period.

The popups are `WS_EX_NOACTIVATE` and answer `WM_MOUSEACTIVATE` with
`MA_NOACTIVATE`, so Explorer never loses focus to something that merely
appeared. The one exception is a click inside a document a preview handler is
showing: that is the user reaching for it, to select and copy, which takes the
keyboard. So while the pointer is over the document - and only then - the
preview drops `WS_EX_NOACTIVATE`, the click activates it like any other window,
and the handler is given focus. A handler built on WebView2 answers the click's
activation itself without asking the frame, which is why the style has to
follow the pointer rather than being decided in `WM_MOUSEACTIVATE`. When the
preview goes, focus goes back to Explorer. They are per-monitor DPI aware,
follow the light/dark setting, and use rounded corners on Windows 11.

Detection is driven by a 60ms tick on the worker thread rather than by mouse
messages. The hook must stay off the input path, and a tick is also the only
thing that notices the pointer *leaving* — no single event gives you that.

**Files** get a preview, by one of two routes.

Where a preview handler is registered for the type, that handler is hosted —
the same `IPreviewHandler` Explorer's own preview pane uses. That is what makes
a PDF scrollable and code syntax-highlighted: none of it is reimplemented here,
it is whatever is already installed. Move the pointer into the preview to
scroll it; it stays open while the pointer is inside.

A handler takes as long as it takes, and nothing here can hurry it: a long
document can keep one busy for seconds. The box says "Loading preview..." until
the handler has drawn, painted before the handler is asked for anything,
because an empty box for that long reads as broken rather than busy.

A handler built on WebView2 — PowerToys' code, Markdown and SVG previews —
is given a browser folder of its own, under
`%LOCALAPPDATA%\ExplorerExtras\WebView2`, one per handler. Such a handler picks
its folder itself, and Explorer's preview pane runs the same handler at low
integrity. WebView2 cannot share a folder between browsers at different
integrity levels, so whichever starts second sits on its own "Loading..." bar
for as long as the other is open. A preview here would wait on Explorer's pane
and block it in turn. WebView2 takes `WEBVIEW2_USER_DATA_FOLDER` over the folder
the handler asks for, and the viewer process a handler starts inherits this
process's environment. The variable is set only while the handler is being
called, so nothing else started from here sees it.

Otherwise it falls back to a shell thumbnail — images and video poster frames,
which have no handler registered. Extraction runs on its own STA thread
(`ThumbnailLoader`) because `GetImage` can take seconds for an uncached video
and would otherwise freeze the tip. Only the newest request survives; hovering
down a list discards the ones overtaken on the way.

**Animated GIFs play.** Nothing registers a preview handler for image/gif, and
a shell thumbnail is one frame of an animation - usually the least interesting
one, since plenty of GIFs open on a blank frame or a title card. They are
decoded with GDI+ rather than WIC, because GIF frames are not whole pictures:
most are a patch of changed pixels plus a disposal rule for what to do with
what was underneath, and GDI+ applies all that and hands back composed frames.
Each frame is shown for the delay it asks for; one asking for less than 20ms
gets a tenth of a second, which is what browsers do with the same file. A GIF of
a single frame is not animated at all, so it falls back to the thumbnail path
as before.

**Audio and video** have no registered preview handler, so they are played
directly through Media Foundation's `IMFMediaEngine` in windowed mode — video
renders into the preview window, audio gets a slim strip rather than a large
black rectangle. Playback starts at half volume, since a hover should not
startle, and stops the moment the preview closes. A second switch opens media
paused instead, for when a hover should not make a sound at all until the play
button is pressed.

Media previews carry a transport strip: elapsed time, a progress bar, and time
remaining counting down. Click the bar to seek, click the video to pause. Only
the strip repaints on each tick, so the video is never disturbed by it.

Video renders into a **child window** sized to the content area rather than into
the preview window itself. In HWND playback mode the Media Engine paints over
the whole window it is handed, which swallowed the transport strip and footer a
moment after playback began. Audio needs no such child — there is no video
stream to paint — so it draws the track's album art directly, falling back to a
slim strip when the file carries none.

Every preview footer shows the file name, its size, and when it was created and
last modified, in your locale's own date formats. The window is never narrower
than those two lines: a small picture - a 100 pixel GIF, say - would otherwise
cut the date in half, so the footer is measured and sets the floor for the
width, capped so that a long name ellipsises instead of stretching the window
across the screen.

Tips, file previews, media playback, whether media starts playing on hover, and
the folder counts are five separate switches in the settings window, so any
part of this can be turned off without losing the rest.

Folder rows are annotated with what they hold - "8 folders, 1 file", right
aligned and dimmed - so a busy folder is obvious before you open it. Those
counts are **immediate children only, never recursive**. A recursive total
means walking a whole tree, which is why Explorer itself shows no folder size in
a details view. Counting also stops at 2000 entries per folder and reports
"2000+ items", so one enormous folder cannot hold up a tip: listing `C:\Windows`
costs 192ms with counting against 13ms for an ordinary folder, and without the
cap it would be far worse. Switch the counts off and the cost disappears
entirely — the code then only asks whether a folder is empty, which stops at its
first entry.

**Window tabs** get the same treatment: hovering the **leading third** of a tab
drops its folder's contents down beneath it. Only that third, so moving across a
tab on the way to clicking it does nothing; and never the active tab, which is
already on screen. The zone tints while the pointer is in it, so it is obvious
what opened the drop-down — a translucent `WS_EX_TRANSPARENT` layered window
over the tab, since we cannot draw inside Explorer's XAML.

Tabs are matched to their folder on the tab's label, since the XAML tab strip
and the `ShellTabWindowClass` children have no handle in common.

The tint is drawn with `UpdateLayeredWindow` from a premultiplied 32bpp DIB,
because it needs per-pixel alpha: it fades out towards the right, and its
top-left corner is cut to the tab's own radius with fractional coverage so the
curve is not jagged. `SetLayeredWindowAttributes` can only apply one alpha to a
whole window, which is why it is not used here.

**Address bar crumbs and navigation pane entries** do it too. Both name folders
you can see and cannot see into, which is the whole point of the tip. A crumb
drops down from the address bar; the crumb before the current one lists the
current folder's siblings, which is how you go sideways — Windows to Program
Files — without going up first. The last crumb is skipped, since its contents
are the view you are already looking at. A pane entry opens beside itself, the
way one tip level opens from another, pinned entries included.

Neither place says what it points at, so both have to be resolved.

**A crumb** is matched against the path the tab is showing, taken apart by name
— which is what crumbs are made of — comparing each step's leaf and the
folder's display name: "Windows" and "OneDrive" come from one, "Local Disk (C:)"
and "Aryeh - Personal" from the other. Climbing the shell namespace instead is
the obvious approach and it is wrong, which took a bug report to find: walking
up from `C:\Users\<name>\OneDrive\Apps` gives the OneDrive node and then the
desktop, so Users, the drive and This PC are not on that route at all, while the
crumbs above it say exactly those words. The address bar spells out a path; the
namespace is a different tree that happens to end at the same folder. The
namespace walk stays as the fallback for what a path cannot spell — This PC
among it — running from the drive root as well so that it is still reachable
from inside a OneDrive folder.

A crumb also belongs to whichever tab is in front, and nothing outside Explorer
can say which that is: with three tabs open, all three tab windows and all three
views report themselves visible. So every tab of the window gets a try,
frontmost first by Z-order, and the first with an ancestor of that name wins.
Matching against real ancestors means a hit is a real folder even where the
guess about which tab is in front is wrong.

**A pane entry** is resolved from the trail of names above it, walked down from
the root of the shell namespace — and three things there had to be measured
rather than assumed:

- The root is `SHGetDesktopFolder` and nothing else. Every `IShellItem`
  spelling of "desktop" gives the *directory* of that name, whose children are
  the user's own files rather than This PC.
- The tree's own root is a `Desktop` node that is never drawn and reports no
  rectangle. Counting it as a step sends the walk looking for This PC inside
  the Desktop folder.
- A pinned entry is not in the namespace under the name the pane gives it: it
  is called `Downloads (pinned)`, state and all. The first and last Quick access
  entries also carry a landmark for screen readers in front:
  `Start of Quick Access - All Dev (pinned)`, `End of Quick Access - ...`.
  Those are matched from the Quick access folder's side, by the name the folder
  holds, found as whole words anywhere in the pane's, rather than by cutting
  anything off the pane's — which would mean knowing those words in every
  language Windows ships in. Where several fit, the name ending latest wins (the
  folder's name follows the landmark), then the longest.

**Dropping into a tip** works the other way round: pick a file up in the view,
rest the pointer on a folder or a tab, and the tip opens under the drag. Resting
on a folder row inside it springs that level open too, so a file can be carried
down several levels and let go at the bottom - all without navigating anywhere
or opening a second window. A folder row takes the drop itself; anywhere else in
the tip drops into the folder the tip is listing.

What a drop *means* is never decided here. `TipDropTarget` binds the row's own
shell drop target (`IShellItem::BindToHandler` with `BHID_SFUIObject`) and
forwards to it, so copy against move, what the modifier keys do, `.lnk` and
`.zip` targets and every installed drop handler behave exactly as they do in
Explorer. `IDropTargetHelper` keeps the source's drag image following the
pointer across our window.

Two things fall out of a drag being in progress. Previews are suppressed: a drop
cannot land in one, and it would cover whatever the drag was heading for. And
Explorer's automation provider stops naming its rows while it drags, so a hit
test that comes back as a row with no name is retried a few times rather than
written off - without that, the tip never opens mid-drag at all.

A press that starts inside a tip or a preview is none of that. It is the user
working in our window - selecting text, dragging a scroll bar - and until the
button comes up nothing opens, closes or moves, wherever the pointer wanders.
A selection that overshoots the edge of a preview is still a selection. A
double-click there selects a word rather than going up a folder or closing
anything.

**Leaving** is deliberately forgiving. The pointer travelling from a row to what
that row opened rarely goes in a straight line, and an exact hit test makes the
popup vanish mid-journey — the common way to lose a preview is to clip the
corner of the gap on the way to it. So the pointer is allowed to be anywhere in
any open window, the row it came from, the corridor between each of those pairs,
or within 16dip of any of them, and it has 800ms outside all of that before
anything closes. A tip that has been filtered down counts by the largest
footprint it has had rather than its current size, so shrinking the window does
not move the pointer out from under itself.

**Right-click** any row, or the preview, for Explorer's own context menu —
the real `IContextMenu`, so every installed shell extension is in it. **Drag**
any row, or a preview by its frame, and it becomes a real OLE drag source via
`SHDoDragDrop`,
droppable anywhere that accepts a file. Both need `OleInitialize` on the worker
rather than plain `CoInitializeEx`, and both run modal loops that keep pumping
our tick timer — hence the `modal_` guard, without which the tip would dismiss
itself out from under the menu.

**Keyboard**: up/down move, right expands a folder, left returns to the parent
level (and closes at the first), Enter opens, Escape dismisses. The top row is
selected when a tip appears.

**Typing filters the list.** Any letter, digit or punctuation narrows the tip to
the names containing what has been typed, matched case-insensitively and
anywhere in the name rather than only at the start; backspace rubs out a
character and Escape clears the filter before it dismisses anything. A footer
appears with the text and how many of the folder's items survived it, since the
tip has no focus and nothing else would explain the list changing.

The popup is placed against the row it came from every time its size changes,
not once when it opens. A long listing gets pushed up the screen to fit on the
monitor; filtered down to a few rows it is short again, and belongs back beside
the row that opened it rather than stranded where the long version had to go.

A filter searches the whole folder, not the 300 items a tip lists: on the first
keystroke a truncated listing is re-read in full, so a name that is there is
never reported missing. That re-read defers row icons — `SHGetFileInfoW` opens
each file and parses an icon resource out of every executable, which is three
seconds for `System32` and 66 milliseconds without — and the rows that end up
on screen resolve theirs as they are drawn.

Since the tip never takes focus it receives no key input, so `KeyboardHook`
borrows these keys — but only while a tip is on screen, and never when
Ctrl/Alt/Win is held, so Explorer's own shortcuts are untouched. (Shift is
allowed through for typing and blocked for the arrows, which Explorer uses to
extend a selection.) It also swallows the matching key-up, so no application
sees a dangling press.

### Opening a folder from a tip

Activating a folder opens it in a **new window**, not a new tab, and that is a
platform limit rather than a choice. Windows registers an `opennewtab` verb
under `HKCR\Folder\shell`, but it is marked `OnlyInBrowserWindow` and Explorer
contributes it from its own frame menu. An out-of-process context menu for the
same item never carries it — the verbs actually offered are `open pintohome …
copyaspath cut copy link delete properties`, with no browser verbs at all.
Handing the menu a site that vends `SID_SShellBrowser` does not change this.

The only thing that would work is the undocumented `ITabWindowManager`, and a
feature that exists only as long as an undocumented interface does is not worth
shipping. The code attempts the verb anyway and falls back, so it will start
working if the shell ever exposes it.

## Recent folders

Explorer remembers recent *files*, and pinned folders. It does not offer the
folders you actually had open, and a tab you closed is gone. The tray menu keeps
a list of them, most recent first.

Noticing them is nearly free, because the shell already knows: the same
`IShellWindows` enumeration the tips use lists every window and tab with the
folder each is showing. The worker looks every two seconds, gated on there being
an Explorer window at all - the cheapest possible check, and worth it for
something that runs for as long as the machine is on. Only folders that are new
since the last look are recorded, or two windows sitting open would shuffle past
each other in the list on every poll and rewrite the file for it.

Anything currently open is left out of the menu. A list that offers you a folder
already on screen is noise, and a folder you can see is not one you need help
getting back to.

**Clicking an entry opens a new window; Ctrl+clicking browses there in the
Explorer window you were last in.** The second is the closest thing to reopening
a tab that works from out here, for the reason in "Opening a folder from a tip":
the shell will not hand out its new-tab verb. It also cannot ask which window
you meant at the time, because by then the tray owns the foreground and Explorer
does not - so the tick remembers the last Explorer window that *was* in front,
which is the only useful answer to "the one I was just in".

The list holds forty and shows a dozen. It lives in `recent.txt` beside the
settings, which means it is a record of where you have been, in plain text, on
your own disk - Explorer keeps one of those too, but this is a second copy.
Settings has a switch to stop it being kept, and a button to forget the lot.

![The tray menu showing recent folders](docs/recent-folders.png)

## Settings

Every option lives in a window of its own. The tray menu keeps only what you
reach for in a hurry: the master switch, the recent folders, a way into the
settings, and Exit.

![The settings window](docs/settings.png)

A context menu of fifteen checkboxes is a settings window with worse manners.
It cannot group anything, it cannot explain anything, and it closes the moment
you change one thing - so checking two boxes means opening it twice.

The window is drawn to look like the rest of Windows 11: rounded cards, toggle
switches, the system accent colour, Segoe UI Variable, and the same surface
colours the Settings app uses - all of which follow the light or dark theme,
and change with it while the window is open.

**It is not WinUI.** WinUI 3 would match by default, but an unpackaged app that
uses it needs the Windows App SDK: either every user installs a runtime first,
or around eighty megabytes of DLLs ship beside the executable. That is a poor
trade for one window, in an app whose whole distribution story is a single
signed file you can download and run. So the rows are drawn by hand.

Underneath, though, they are **real checkboxes and buttons** - custom drawn
rather than replaced. Tab moves between them, Space toggles the focused one,
the focus rectangle is real, and a screen reader sees checkboxes with check
states rather than a picture of some. That is the reason not to draw the whole
window as one canvas, which would have been less code.

A setting that only matters while another one is on lives inside it, behind a
chevron, the way the Settings app nests its own. Collapsed to start with, and
opening one makes the window taller when there is room for it. Rows whose
feature is switched off are greyed rather than hidden, so turning something on
does not make new controls appear from nowhere.

**The window fits the screen it opens on.** It sizes itself to its contents,
capped at nine tenths of the work area, and the rows scroll inside it — mouse
wheel, scroll bar, or just tabbing, since moving the focus to a row below the
fold brings it into view. Drag it to whatever size you like: below the width
where the text would start ellipsising it will not go, nor below a couple of
rows tall, but taller than its own contents is allowed on purpose. That looks
like wasted space until a group is opened into it, and a window that cannot be
given the room has to scroll every time one is. Once it has been resized by
hand it keeps that size, and opening a group no longer resizes it: a size you
chose is a decision, not a starting point.

Both surfaces run through one handler: the window sends the host the same
command ids the menu sends, and whichever one made the change, the other
redraws from the settings rather than from what was clicked.

### Updates

A minute after it starts, and once a day after that, the app asks GitHub for
the latest release. When it is newer than the running copy, a notification says
so once, and clicking it opens the release's download page. The tray menu then
offers "Download v…" at the top, and the settings window says the same under
the switch, until the new version is running. Nothing is downloaded or
installed.

The repository is public, so this needs no token: it is one anonymous request
to `api.github.com/repos/aryehsilver/ExplorerExtras/releases/latest`, compared
with the running copy's own version resource, which is what the release
workflow stamps. GitHub allows sixty such requests an hour from an address, and
this makes one a day. Offline, or with GitHub refusing, nothing is shown; the
log says which it was. "Check for updates" in Settings turns it off.

## What it looks like

Hover a folder and its contents appear beside it. Hover a folder in that list
and it cascades again, as deep as you like. Folders with nothing in them get no
chevron, so the arrow never promises something that isn't there. Each folder is
annotated with what it holds — "8 folders, 1 file" — so a busy folder is
obvious before you open it.

![Subfolder tips cascading from C:\Windows\Boot](docs/subfolder-tip.png)

Window tabs work the same way. Hover the leading third of an inactive tab and
its folder drops down beneath it; that zone tints so it is obvious what opened
it, and the rest of the tab stays an ordinary click target.

![A window tab dropping down its folder](docs/tab-hover.png)

So does the address bar. Hovering a crumb lists that folder, and the crumb
before the current one holds the current folder's siblings — sideways in one
move, without going up first:

![The address bar crumb for C:\Windows dropping down its contents](docs/breadcrumb-tip.png)

And so does the navigation pane, pinned entries included, opening beside the
entry the way one tip level opens from another:

![A navigation pane entry opening its folder beside it](docs/nav-pane-tip.png)

**Type to narrow it.** Any letter filters the open tip to the names containing
what you typed, anywhere in the name rather than only at the start. The footer
says what was typed and how much of the folder survived it — and the search is
of the whole folder, not the 300 items a tip lists:

![A tip filtered to the thirteen items of System32 matching "driv"](docs/filter.png)

**Drop into it.** Pick a file up in the view, rest on a folder or a tab, and the
tip opens under the drag; rest on a folder row inside it and that level springs
open too, so a file goes down several levels and lands at the bottom without
navigating anywhere:

![A file being dragged through two levels of tip onto a folder](docs/drop.png)

Hover a file instead and you get a preview of it. Images use a shell thumbnail:

![Image preview](docs/image-preview.png)

Anything with a registered preview handler is hosted directly — the same
component Explorer's own preview pane uses — so code and markup arrive
syntax-highlighted and PDFs scroll:

![Syntax-highlighted XML preview](docs/code-preview.png)

Audio and video play, with elapsed time, a progress bar you can click to seek,
and the time remaining counting down:

![Audio preview with transport controls](docs/media-preview.png)

Every preview footer carries the file's name, size, and when it was created and
last modified.

## Build prerequisites

Visual Studio with the **Desktop development with C++** workload, and a Windows
SDK. Nothing else: no vcpkg, no NuGet, no submodules.

The project deliberately does not pin a platform toolset or an SDK version, so
it picks up v145 (VS 2026) or v143 (VS 2022) and whatever SDK is installed. That
is also what lets the GitHub runner build it without a word of configuration.

A build that stops at `MSB8003: The PlatformToolset property is not defined`
means the C++ tools component is missing rather than anything being wrong with
the project - the `Platform.Default.props` that supplies the default toolset
ships with it. Adding it takes about 2 GB and elevation:

```
"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vs_installer.exe" modify --installPath "<your VS install>" --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 --norestart
```

Then:

```powershell
.\build.ps1 -Configuration Release -Run
```

The build script stops any running instance first, since it locks the output
binary.

`-Run` starts the result through WMI rather than directly, so that it runs as
if started from Explorer. That matters when the shell is inside a packaged app
- Claude Desktop's terminal is one, and nothing says so. Its children get that
app's private copy of the registry and AppData: a copy started from there
writes its startup entry where Windows never looks, and is ended whenever that
app restarts. Both happened here, and looked exactly like the app failing to
start with Windows and then dying without a trace.

## How it works, and why it is built this way

QTTabBar hooked Explorer from the inside: a band object loaded into
`explorer.exe`, subclassing its windows. That is why it broke on Windows
updates. None of it is necessary.

Everything here runs out-of-process:

| Need | Mechanism | Measured on Windows 11 26200 |
| --- | --- | --- |
| Is the pointer over an Explorer window? | `WindowFromPoint` + `GetAncestor` + class check | 0.16–0.39 ms |
| Empty space, or a row? | UI Automation `ElementFromPoint`, walk to `ListItem` / `UIItemsView` | ~1–2 ms |
| Which tab is the pointer in? | `IShellWindows` → `IServiceProvider(SID_STopLevelBrowser)` → `IShellBrowser::GetWindow`, matched against the `ShellTabWindowClass` under the pointer | — |
| Which tab is in front? | nothing will say: every tab window of a frame reports itself visible. Z-order first, then check the answer against what was asked for | — |
| Go up a folder | `IShellBrowser::BrowseObject(NULL, SBSP_SAMEBROWSER \| SBSP_PARENT)` | `S_OK` in 0.7 ms |

If this process crashes, Explorer is untouched.

### Three things Windows 11 gets you wrong

These were each measured on this machine, not assumed. They are the reasons the
code looks the way it does.

**1. Every tab is its own `IShellWindows` entry, and they all share one HWND.**
A five-tab window returns five entries, all reporting the same top-level
window, so matching on the frame HWND alone is ambiguous.

The disambiguator is `IShellBrowser::GetWindow()`, which returns that tab's
`ShellTabWindowClass` — unique per entry, and reachable from a screen point by
walking up from `WindowFromPoint`. `FindTabWindow` does exactly that.

**Do not use view visibility for this.** It is the obvious approach and it is
wrong: on a restored three-tab window, all three `SHELLDLL_DefView` windows
report `IsWindowVisible == true`, so "the visible one" picks whichever entry
comes first — usually a background tab. `BrowseObject` on a background tab's
browser then fails with `E_FAIL`, intermittently, depending on tab order. The
same heuristic fails the other way when the window is minimised: *no* view is
visible and nothing resolves at all.

**2. Shell COM must run on an STA thread.** Called from an MTA, `QueryService`
and `QueryActiveShellView` both return `S_OK` and then hand back **null window
handles**. No error, no failed HRESULT — it simply produces nothing. The worker
thread is apartment-threaded for this reason. It uses `OleInitialize` rather
than `CoInitializeEx` — same apartment, plus the OLE that drag-and-drop and
shell context menus need.

**3. `ListItem` bounding rectangles are logical, not clipped.** With the preview
pane open the file list was 151 px wide while every row reported a width of
598 px. Hit-testing at a row's own centre lands outside the visible view and
returns the wrong element. Rects must be intersected with the `UIItemsView`
viewport before they are used for anything positional.

Also: `ElementFromPoint` returns the *deepest* element — over a row that is the
`UIProperty` "Name" cell, not the row — so the code walks up the control view
to find the `ListItem` ancestor. Empty space returns `UIItemsView` directly,
which is what makes the discriminator clean.

## Threading

```
main thread (STA)            worker thread (STA)
  tray icon, menu              OleInitialize
  WH_MOUSE_LL hook             IUIAutomation, IShellBrowser
  WH_KEYBOARD_LL hook          tips, previews, drop targets
       |                              ^
       | gesture or key               |
       | (arithmetic only)            |
       +------ PostMessage -----------+
```

The mouse hook callback runs on the input path. It does nothing but double-click
arithmetic and a `PostMessage`, and it always calls `CallNextHookEx` — the click
reaches Explorer exactly as the user made it. Every call that can block (COM,
UI Automation) happens on the worker.

The keyboard hook is the one place anything is swallowed, and only ever a key an
open tip is using while Explorer has focus. It swallows the matching key-up too,
so no application is left holding a press that never ended.

A third thread, the watchdog, asks the other two once a second whether they will
take a message — the same test Windows uses to decide a program has hung. "Every
call that can block happens on the worker" is a promise about this code, and the
calls go into Explorer, shell extensions and preview handlers that make no such
promise. Twice a thread here has stopped answering, and all anyone saw was the
app gone hours later: Windows closes a hung program the next time something
touches one of its windows, and the report it files names no thread and no
stack.

So after ten seconds without an answer the log gets which thread it is and where
it is stuck, function by function. After thirty, a fresh copy starts and this one
ends, so a hang costs half a minute rather than the rest of the day. A copy that
was itself such a restart, and hangs again within ten minutes, is left alone: a
loop of restarts is worse than one hang.

The first hang it caught was the hit test. UI Automation waits two seconds to
connect to a window and twenty for each call by default, and a hit test makes a
dozen calls. Over a window whose UI Automation provider had stopped answering,
one test held the worker for 31 seconds, and the watchdog restarted the app. The
timeouts are now half a second each; a healthy Explorer answers in 31 ms at
most. A test that runs out of time stops there and returns "nothing here", and
that window is left alone for five seconds rather than asked again on the next
tick. A window Windows already counts as hung is not asked at all. Over the same
stalled window, a test now gives up in 0.55 s.

## Layout

```
src/ExplorerExtras/
  core/       ExplorerSession   shell interop, tab and folder resolution
              RecentFolders     where you have been, for the tray menu
              ViewHitTest       UI Automation hit testing
              ShellItems        reading folders, resolving crumbs and pane entries
              ShellMenu         the shell's own context menu and drag source
              ThumbnailLoader   thumbnails, on a thread of their own
              MouseHook         WH_MOUSE_LL, gesture recognition
              KeyboardHook      WH_KEYBOARD_LL, borrowed while a tip is open
              Worker            the STA thread that owns COM
              DarkMode, Settings, Logging, Paths
  features/   NavigateUpFeature double-click empty space to go up
              SubfolderTipFeature  the chain of tips, previews and highlights
  ui/         TipWindow         one level of the tip
              TipDropTarget     what makes a tip take a drop
              PreviewWindow     the file preview, in its three modes
              PreviewHandlerHost  hosting the registered IPreviewHandler
              MediaPreview      Media Foundation playback and transport
              HighlightWindow   the tint over a tab or a row
              SettingsWindow    every option, drawn as Windows 11 draws them
  host/       TrayHost          tray icon, menu, lifetime
              AutoStart         "start with Windows"
              UpdateCheck       whether GitHub has a newer release
```

`features/` never talks to `host/`, and `ui/` never talks to either. A feature
receives a gesture and acts on the shell; it does not know whether it was
started by the tray app or by anything else, and a window knows nothing about
what is driving it.

## Where things live

The settings and the log sit next to the executable, falling back to
`%LOCALAPPDATA%\ExplorerExtras` when that folder is not writable — an installed
copy under Program Files, say.

- Settings: `settings.ini`
- Recent folders: `recent.txt`, forty at most
- Log: `ExplorerExtras.log` (capped at 1 MiB)
- Auto-start: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, value
  `ExplorerExtras`. On by default; toggle it in Settings.
- Start menu: `Explorer Extras.lnk` in your Start menu's Programs folder, so it
  can be found and started again after Exit. There is no installer to make it,
  so the app does, the first time it runs, and repoints it whenever the
  executable moves. Delete it and it stays deleted. A copy run straight out of
  the zip leaves the Start menu alone.

### When "Start with Windows" does not

The setting being on is not the same as Windows agreeing to do it, and the two
come apart in three ways. All three are checked on every start, and written to
the log whether or not anything is wrong.

**The app moved.** This is one file with no installer, so being run from
Downloads and then put somewhere permanent is the normal course of events — and
the Run entry still names the old place. The entry is now compared against the
running executable and rewritten when they differ, so moving the app repairs
itself the next time it runs.

**Windows is blocking it.** Switching an app off in Settings → Startup apps
writes to a different key that silently overrides the Run entry, which stays
exactly as it was. That key is read now, and the setting says so instead of
claiming everything is fine. Switching "Start with Windows" off and on clears
it — that is the one thing that will, because it is the one time it was asked
for. Nothing here undoes that switch on its own: turning it off was a decision.

**It is running from inside the zip.** Double-clicking the executable without
extracting it first runs it from a folder Windows invented and will delete, so
any startup entry points at a copy with a short life. The setting says so, and
says what to do about it.

## Diagnostics

Settings → **Log what is under the pointer**. It waits three seconds so you can
move the pointer over Explorer, then writes to the log the full UI Automation
ancestor chain at that point, and - when the pointer is over an Explorer window
- every tab of that window: which of them Windows calls visible, and what folder
each is showing.

That is what to send if something does not open where it should. Both halves of
the address bar bug were read straight out of one of these: the chain said the
hit test was finding the crumb, so the fault was in what happened next.

If it stopped responding, search the log for `watchdog:`. Those lines say which
thread stopped and list where it was, innermost call first, and the copy that
took over says which one it replaced. From a downloaded build, frames in the app
itself read as `ExplorerExtras+0x1a2b`; the `.pdb` attached to each release
turns those back into names.

## The one undocumented dependency

`DarkMode.cpp` calls three uxtheme exports by ordinal (135, 136, 133) so that
menus follow the system theme, as they do inside Explorer — the tray menu and
the shell context menus both. A menu shown from an ordinary Win32 process
renders light whatever the system setting says, and there is no documented API
for changing that.

The settings window also asks for the undocumented `DarkMode_Explorer` theme
class on its controls. That one goes through `SetWindowTheme`, which is
documented; the class name is not.

It is confined to appearance and every lookup is guarded, so if the ordinals
move the menus render light and nothing else changes. That is the line: this is
cosmetic and degrades to a slightly wrong colour, unlike using undocumented tab
interfaces where the feature itself would depend on them. Delete this one file
and its call sites to remove the dependency entirely.

The settings window's own colours are not theming APIs at all: the accent comes
from the palette Explorer keeps in the registry, and the surfaces were read off
the Settings app pixel by pixel, which is why the toggles are exactly the colour
Windows draws its own.

## Deliberate non-goals

- No mouse event is ever swallowed, so Explorer's own behaviour is unchanged.
  Keys are, but only the ones an open tip is using, only while one is on
  screen, and only when Explorer has focus.
- The desktop is ignored entirely: only `CabinetWClass` and `ExploreWClass`
  windows are touched, so nothing here can misfire on another application.
- Double-clicking to go up is the file list only - never the navigation pane,
  the tab strip or the address bar, which all have their own click behaviour.
  Hovering those for a tip is a separate thing, and does work.
- No elevation. `uiAccess="false"`, `asInvoker`.
