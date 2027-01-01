# DualPane

A small, portable dual-pane file manager for Windows 10 and 11.

Each pane is a real Windows folder view, the same one File Explorer and the
Open/Save dialogs use. So thumbnails, right-click menus (including 7-Zip and
similar), drag and drop, rename, undo and copy progress all work as usual.
DualPane runs as its own program, so if it ever crashes, File Explorer, the
taskbar and the desktop aren't affected.

## Using it

Copy `DualPane.exe` anywhere, such as a USB stick, and run it. There's nothing
to install.

The first time you run it, Windows SmartScreen may warn you because the app
isn't code-signed. Click **More info**, then **Run anyway**.

### The top row

| Button | What it does | Shortcut |
| --- | --- | --- |
| Recent | Files that changed or arrived in the past week (see [Recent files](#recent-files)) | |
| Favorites ˅ | Your favorite folders (see [Favorites](#favorites)) | Ctrl+1 to 9 |
| Pairs ˅ | Two folders saved together (see [Saved pairs](#saved-pairs)) | Ctrl+1 to 9 |
| Swap | Swaps the two folders | Ctrl+U |
| Sync | Copies what's new or different from the active pane's folder to the other pane's folder (see below) | F9 |
| Basket | Files collected from several folders, to copy or move together (see [Basket](#basket)) | Ctrl+B adds |
| Quick Share | Files received from your phone | |
| ⋯ | History (see [History](#history)), updates (see [Updates](#updates)), tools, About DualPane | Ctrl+H opens History |

These buttons are in the title bar. In a narrow window, they show just their
icons. Drag the empty space between them to move the window, or double-click it
to maximize. Click the icon at the far left for Move, Size and so on.

Each pane is a card. Its header shows the folder's icon, name and path, and takes
its color from the icon. These are in the header too:

| Button | What it does | Shortcut |
| --- | --- | --- |
| ☆ | Adds this folder to your favorites, or removes it | Ctrl+D |
| Filter | Opens the [search box](#search-box); ✕ clears and closes it | Ctrl+F |
| View | Icon sizes, list, details, tiles or content; sort by and group by; preview; navigation pane; show file name extensions, hidden items or item check boxes; refresh | Ctrl+Shift+1 to 8, Alt+P, F5 |

Sort by, Group by and View are also on the right-click menu for an empty spot.

In the details view, the Name column takes the room the other columns leave. To
use your own width for it, turn off **View > Name column fills the pane**.

To copy or move files to the other pane, drag them there, use the right-click
menu, or press F7 (copy) or F8 (move). Ctrl+M shows the selected folder (or,
with nothing selected, this folder) in the other pane.

### Glass theme

**⋯ > Glass theme > Use the glass theme** shows your Windows wallpaper, softly
blurred, behind the whole window. It's off until you turn it on. The menus are
frosted glass then too: they show a blurred picture of what was behind them when
they opened.

* **Show the windows behind DualPane** shows whatever is really behind it: your
  browser, a video or the desktop, blurred by Windows. It needs Windows 11
  22H2 or later, and **Settings > Personalization > Colors > Transparency
  effects** turned on. When Windows turns the blur off, such as while saving
  energy, DualPane shows your wallpaper or picture until it's back.
* **Show the Windows wallpaper** follows your wallpaper when it changes, also
  in a slide show, and uses the one of the monitor DualPane is on.
  **Choose a picture...** uses a picture of your own instead. With a plain
  desktop, you get its color with a glow of the accent color.
* **More see-through**, **Balanced** and **Easier to read** set how much you see
  of it. Bright pictures are dimmed more, so names stay clear.

It works in dark and light mode. Menus and the floating preview
are always blurred. Dialogs, documents in the preview and the navigation pane
stay solid. It's off while Windows uses a contrast theme.

### Preview

Click **Preview** in a pane, right of **View** (or press Alt+P), to open a small
card that floats over DualPane, so your columns stay visible. It's one card for
both panes: it follows the file you select in either. Drag it by its top bar,
also to another screen, and make it larger or smaller at its edges or lower
right corner. DualPane remembers where it was and how large.

The **pin** puts the preview inside the pane, as a column. Then each pane has
its own, and you drag the line on its left to make it wider or narrower. Click
the pin there to let it float again.

Below the details are buttons that fit the file:

* **Photos:** View, Rotate (hold Shift to turn it left) and Share.
* **Videos:** Play, Trim and Share. **Music:** Play, Queue (plays it after the
  current song) and Share.
* **ZIP and other archives:** Extract, Open and Share.
* **Other files:** Open and Share. **Folders:** Open.

Select a file to see:

* **Pictures:** a large preview.
* **PDFs, Word, Excel, PowerPoint and other files:** Windows' own preview, the
  same one File Explorer shows, when the app for that kind of file provides
  one.
* **Text and code files:** the text, in a scrollable box (the first 256 KB of
  large files).
* **Videos and music:** a still frame, or the album's picture.
* **Archives:** the first files and folders in it, and how much it holds.
* **Details:** type, size and dates, plus dimensions, date taken, camera,
  length, artist, album or page count when the file has them.

With several items selected, it shows how many and their total size.

### Sync

**Sync** (F9) copies from the active pane's folder to the other pane's
folder, one way only. It never replaces or deletes anything in the other
folder. First it compares the two folders and shows what it will do:

* **New:** files and folders that aren't in the other folder yet are copied.
* **Changed:** when the other folder has a file with the same name but
  different contents (a different size or date modified), the copy gets a
  number added, like `Report (2).pdf`, so both are kept.
* **Already the same:** files with the same name, size and date are skipped.
  So is a file that an earlier sync already copied as `Report (2).pdf`, so
  running Sync again doesn't pile up copies.

**Include subfolders** compares and copies the folders inside too (on by
default). **Compare contents** reads both files when they have the same name and
size, instead of going by the date: a file whose date changed but not its
contents isn't copied again, and a difference the date doesn't show is found.
It's slower, because it reads the files. Files that are only in the cloud are
still compared by date, so Sync doesn't download them. **Reverse direction** swaps which way it copies. Click **Sync** to
start; Windows shows its usual progress window, and Ctrl+Z undoes it.

Windows' own `desktop.ini` and `Thumbs.db` files, system files and folder
links (junctions) are left out.

### Favorites

Click **Favorites** in the top row for a menu of your favorite folders.

* **Add a folder:** click the ☆ star in a pane's header (or press Ctrl+D) to add
  the folder that pane shows. The star turns solid for a favorite; click it
  again to remove it. You can also drag folders from a pane, or from File
  Explorer, onto the top row. Dragging only adds a favorite; nothing is copied
  or moved.
* **Open one:** click it to open it in the active pane. Ctrl+click opens it in
  the other pane. Ctrl+1 to Ctrl+9 open the first nine.
* **Rearrange:** right-click one in the menu for Move up, Move down, Open in
  left or right pane, and Remove.
* **One-click buttons:** turn on **Show favorites on the bar** in the menu to
  also have your favorites and pairs as buttons in the top row. You can drag
  those to rearrange them, and middle-click opens one in the other pane. When
  there are more than fit, **»** lists the rest.
* Your favorites are also in the menu that opens when you click a folder's name
  or icon at the top of a pane.

#### Saved pairs

A saved pair remembers both open folders, so one click opens the two of them.

* **Save one:** open the two folders and choose **Pairs > Save the two open
  folders** (or press Ctrl+Shift+D). It's named after the folders, like
  **Downloads | Pictures**.
* **Open one:** choose it in the **Pairs** menu. The first folder opens on the
  left and the second on the right.
* **Change one:** right-click it in the menu to rename it, to change it to the
  folders that are open now, to move it, or to remove it. While a saved pair is
  open, the icon on the Pairs button is blue.

Pairs count as favorites, so Ctrl+1 to Ctrl+9 work for them too. The menus show
the key for each one.

A favorite on a drive that isn't connected, such as a USB stick, is greyed out
until the drive is back.

### Basket

Collect files and folders from different places, then copy or move them all at
once.

* **Add:** right-click files or folders and choose **Add to basket**, press
  Ctrl+B, or drag them onto the **Basket** button. They stay where they are:
  the basket only remembers them. The button shows how many it holds.
* **Drop off:** open the folder they should go to and click **Basket**. **Copy
  here** and **Move here** send everything to the active pane's folder, which is
  named above the buttons. **Compress** puts everything in one
  [ZIP or 7z](#making-archives).
* **Take something out:** click its **✕** (or pick it with the arrow keys and
  press Delete). **Empty** takes everything out. Neither deletes any files.
  Ctrl+B on files that are already in the basket takes them out too.

After a copy, everything stays in the basket, so you can copy it to another
folder too. What was moved leaves it; anything you skipped stays. The basket is
remembered when you close DualPane. It holds up to 500 files and folders, and
one that has been deleted or renamed since shows **Not found**.

If two files from different folders have the same name, the second one gets a
number, like `Report (2).pdf`.

### History

**⋯ > History**, or Ctrl+H, lists what you did in DualPane, the newest first, and
undoes any of it, not only the last thing: files you moved, copied, renamed,
deleted or extracted, archives you made, syncs, and photos and phone files that were sorted.

* **Undo** on a line undoes all of it. Click the line to see its files, clear the
  check marks of those that should stay as they are, and click **Undo these**.
  **Show in pane** goes to the files.
* Undoing a copy moves the copy to the Recycle Bin; the original isn't touched.
  A deleted file comes back out of the Recycle Bin, for as long as it's in there.
* If only some files can go back, DualPane says which can't and why, and asks
  first. A copy you've changed since stays where it is. If there's another file
  with the same name now, the one that comes back gets a number, like
  `Report (2).pdf`. Nothing is overwritten.
* **Redo** does again what you just undid.
* **⋯ > Undo "..."** undoes the newest one without opening the list. Ctrl+Z in a
  pane is still Windows' own undo.
* Type in the search box to find a file or folder; a line you open then lists
  only the files that match. Or pick **Moved**, **Copied**,
  **Renamed** or **Deleted**.

The list is kept for 30 days, only on this PC, in `DualPaneHistory.txt` next to
DualPane's settings. **Clear history** empties it; your files stay as they are.

It doesn't have what you do in File Explorer or other programs, files deleted for
good with Shift+Delete, files that were replaced by a copy or move, what you
choose in the classic right-click menu, what you drag with the right mouse
button or out of DualPane, or changes to a file itself, such as trimming a video.

### When names clash

When you drag files into a pane from the other one or from File Explorer, or
copy, move or paste them, and a file with the same
name is already there, DualPane asks first, in a slim bar near the bottom of its
window. **Keep both** adds a number to the new copy's name, like
`Report (2).pdf`. You can also choose **Replace**, **Skip**, **Compare** (see
below), or **Always keep both**, which stops asking. To turn that back off, use **View > Always keep both when names
match**. Enter keeps both, Esc cancels, and the arrow keys go from button to
button. Drag the bar by its text if it's in the way.

**Compare** shows both files side by side: the picture, or the start of a text
file, with the size, date and other details, and which one is newer or larger.
It also checks if they're exactly the same. Then choose Keep both, Replace or
Skip there. With several files you go through them one by one; tick **Do the
same for the other ...** to use one answer for the rest. Back and Esc change
nothing.

If both panes show the same folder, copying makes a numbered copy right away,
like `Report (2).pdf`, and moving does nothing, since the file is already there.

Dragging moves files on the same drive and copies them to another drive, as in
File Explorer; hold Ctrl to copy or Shift to move. You can also drop on a folder
in a pane to put them in there. Windows itself still handles, with its usual
dialog, dragging with the right mouse button, dragging out of other apps such as
zip programs, dropping on a zip file, and dropping on a folder that has a zip
file or shortcut of the same name next to it, or that has the same name as the
folder it's in.

If Windows' dialog shows up when it shouldn't, open **⋯ > Drag and drop report**
right after. It says why the last drop was left to Windows. Nothing is sent
anywhere.

The **Show** options in the View menu are Windows-wide
settings, the same ones File Explorer's View > Show menu changes, so File
Explorer follows them too.

### Each pane

* **Back, Forward, Up:** Alt+Left, Alt+Right, Alt+Up (Backspace also goes back).
* **Path bar:** click any folder in the path to go there. Click the **›** after
  a folder to pick one of its subfolders; the folder you came from is shown in
  bold. When the path is too long to fit, **«** lists the
  folders that are hidden.
* **Other places:** click the folder's name or icon for your favorites and the
  top-level places (Home, This PC, Network and so on).
* **Typing a path:** click the empty space after the path (or press Ctrl+L,
  Alt+D or F4), type a folder path and press Enter. Typing a file's path opens
  it. Esc goes back to the clickable path.
* **Filter:** click it and type to filter the current folder by name as you type. Press
  Enter to search this folder and all its subfolders with Windows Search; the
  results show in the pane. Esc clears the search and returns to the folder.
  Ctrl+F, Ctrl+E, F3 or Ctrl+P opens it too. Going to another folder clears the
  filter. It also suggests matching folders (see [Search box](#search-box)).
* **Status text**, beside the arrows: how many items there are and the free space
  on the drive or, once you select something, how many are selected and their
  total size. Folder sizes aren't counted, because adding them up can take a
  long time.
* **Refresh:** F5, or in the View menu.
* The active pane has an outline in its folder's color and stronger colors. F6
  switches panes.
* Drag the divider to resize the panes. Double-click it to make them equal.

Everything else works as in File Explorer: Ctrl+C, Ctrl+V, Delete, F2,
right-click, and drag and drop between the panes or to other apps.

## Right-click menu

Right-clicking files or folders shows a compact menu like File Explorer's in
Windows 11. Windows only lets File Explorer use its own compact menu, so
DualPane draws one that looks and works the same way:

* A row of icons, which show their names when you point at them: Cut, Copy,
  Move, Rename, Share, **Quick Share** (when
  it's installed) and Delete. Copy puts the items on the clipboard;
  right-click it to copy them to the other pane instead. Move moves them to
  the other pane.
* **Open:** Open, Open with, and for folders Open in other pane and [Open in
  Terminal](#terminal).
* **What fits the file:** **Extract to ...** and **Extract here** for
  [archives](#archives-zip-7z-and-rar), **Rotate left** and **Rotate right** next to each
  other (photos; the menu stays open, so you can turn a photo twice), [Trim or
  edit video](#trimming-and-editing-videos), [Join
  videos](#joining-videos), [Resize picture](#resizing-pictures), [Convert
  to](#converting-files), [Combine PDFs, Edit PDF pages and Make a
  PDF](#pdf-pages) and Set as desktop background.
* **The file itself:** Copy as path (Ctrl+Shift+C), **NanaZip** (when it's
  installed), [Compress to ZIP or 7z](#making-archives), Add to Favorites (folders) and **File tools** or **Folder
  tools**: [Checksum and compare](#checksums-and-comparing-files), [What's
  using this file?](#whats-using-this-file), [Clean up
  folder](#cleaning-up-a-folder), [Find
  copies](#finding-duplicate-files), [Folder size](#folder-sizes), [Find
  similar photos](#finding-similar-photos) and [Sort photos by
  date](#sorting-photos-by-date).
* **Properties.**
* **App extensions:** what other apps add to the menu, such as Quick Share,
  NanaZip and Edit in Notepad.
* **Customize menu:** show the classic menu, **Show button labels** (text under
  the icons), turn the Quick Share button or NanaZip on the main menu off, or
  always use the classic menu.

Right-clicking an **empty spot** in a folder shows DualPane's menu for the
folder:

* A row of icons: **New folder**, Paste, Undo and Refresh. New folder makes
  the folder right there, ready for you to type its name. Paste and Undo are
  gray when there's nothing to paste or undo.
* **View**, **Sort by** and **Group by**, with the same choices as the pane's
  buttons.
* **New:** Windows' own list, such as a text document or a Word file.
* [Open in Terminal](#terminal), [Clean up folder](#cleaning-up-a-folder),
  [Folder sizes](#folder-sizes), [Find
  duplicates](#finding-duplicate-files), [Find similar
  photos](#finding-similar-photos), [Sort photos by
  date](#sorting-photos-by-date), Copy folder path, Add to Favorites and
  Properties, all for the open folder.
* **App extensions** and **Customize menu**, as above.

Shift+right-click shows the classic menu, as in File Explorer. Right-clicking
the column headings still lets you choose the columns.

## Search box

Click **Filter** in a pane, or press Ctrl+F, Ctrl+E, F3 or Ctrl+P.

Before you type, it lists recent files and folders (see
[Recent files](#recent-files)).

* Typing filters the folder as you go.
* A list under the box suggests **folders whose names match**: folders the
  panes have shown, your favorites (with a star), and Desktop, Documents,
  Downloads, Pictures, Music and Videos. Choose one to go there.
* **Search this folder and its subfolders** (or press Enter) and **Search all
  your files** show the results in the pane, where you can open, copy, move
  and right-click them. Searching all your files uses the Windows search
  index for your user folder (Desktop, Documents, Downloads, ...), so it's
  quick. Other drives are only included if they're added to indexing in
  Windows' search settings.
* Up/Down picks from the list, Enter opens it, Esc closes the list, and a
  second Esc clears the search. Del, with the cursor at the end of the text,
  takes the highlighted folder off the suggestions.

## Recent files

* **Recent** (at the left end of the top row, or in the ⋯ menu) shows the
  files in your user folders (Desktop, Documents, Downloads, ...) that changed
  or arrived in the past week, newest first, with the folder each one is in.
  They're the real files, so you can open, preview, copy, move and right-click
  them. Ctrl+click Recent to show them in the other pane. Back or Esc returns
  to the folder you were in.
* **Clicking into an empty search box** lists the files you opened most
  recently and your recent folders. Choosing a file opens its folder with the
  file selected. Start typing to get the usual suggestions instead.

## Quick Share button

Files sent from a phone with Quick Share land in a folder on the PC: Downloads,
unless you changed it in Quick Share's settings. The **Quick Share** button at
the top right shows how many new files have arrived, like **Quick Share (3)**.

* **Click it** for a menu with the newest files. **Sort into folders** sends
  them where they belong (see below), **Open and select the new files** shows
  them in the active pane, and **Move the new files to the other pane** moves
  them in one go. Click one of the files to go to it.
* The menu also has **Mark as seen**, and **Change folder** if Quick Share saves
  somewhere else. If `Downloads\Quick Share` exists, DualPane uses it
  automatically.
* Files count as new once they arrive after you last opened them with the
  button. Anything else that lands in that folder, such as browser downloads,
  counts too.
* To hide the button, right-click it and choose **Hide this button**. The ⋯
  menu brings it back.

### Sorting files from your phone

**Sort into folders** shows every new file and where it will go: photos to
`Pictures\From phone\2026\December`, videos to `Videos\From phone`, and music
and documents to folders like that too. Everything else stays. Uncheck a file to
leave it, or click a group's folder to pick another one. Nothing moves until you
choose **Move them**. A file whose name is taken there is kept as
`name (2).jpg`, and the note that says what was sorted has an **Undo** button.

* **Sorting folders** on the menu sets the folder for each kind of file, and
  whether photos get a folder for each month.
* **Sort new files by themselves while DualPane is open** does all this without
  asking. Files wait until they have fully arrived. It's off until you turn it
  on, and only works when Quick Share has a folder of its own, so that browser
  downloads are never moved.
* **Show a popup when files are sorted** says so in the corner of the screen,
  also when DualPane is minimized: a preview, the folder the files are in now,
  and **Open**, **Show in DualPane** and **Undo**. Quick Share's own popup still
  names the folder they were in before. To see only DualPane's, sign in to
  Quick Share with the same Google account as on the phone, so that it no longer
  asks to accept files, and then turn it off in Windows' Settings > System >
  Notifications. Its question to accept a file is a notification, too.
* **Sort everything in the folder** also sorts the files you've already seen.

## Renaming several items at once

Select several files or folders and press **F2** (or Rename on the right-click
menu). Type a new name pattern and see every new name before anything changes:

* `{name}` is the current name, `{n}` a number and `{date}` the date
  modified, as in `Trip {n}` or `{date} {name}`. A name without `{n}` or
  `{name}` gets a number, as File Explorer does: `Trip (1)`, `Trip (2)`, ...
* **Find** and **Replace with** change text in every name.
* **Numbers from** sets the first number. Numbers get leading zeros when
  needed (01 to 12), so the files sort in order.
* Extensions stay as they are. Names that would clash or aren't allowed show
  in red, and Rename waits until they're fixed.
* Ctrl+Z in the folder undoes the whole rename.

With one item selected, F2 renames it in place as usual.

## Photo viewer

Select a photo and press **Space**, or choose **View photo** in the
right-click menu. It fills the screen DualPane is on.

* **Going through the folder:** the arrow keys, the round buttons at the sides,
  or the strip at the bottom. The photos come in the same order as in the pane.
  Page Up and Page Down skip ten, and Home and End go to the first and last. The
  arrows at the ends of the strip scroll it without changing the photo.
* **Only some photos:** select several before pressing Space.
* **Zoom:** the mouse wheel, or + and -. **Fit** and **1:1** switch between the
  whole photo and its actual size, and so do 1 and double-clicking the photo.
  Drag a zoomed photo to move it. The zoom and the spot stay the same for the
  next photo, to compare how sharp they are.
* **Rotate:** R to the right, Shift+R to the left. The photo is saved that way,
  as with the right-click menu's Rotate.
* **Basket:** B adds the photo to the [basket](#basket) or takes it out. Photos
  that are in it have a checkmark in the strip.
* **Text** shows the text in the photo, to copy it: the button or T. See
  [Copying text from pictures](#copying-text-from-pictures).
* **Copy to** the other pane's folder: the button or F7.
* **Delete** moves the photo to the Recycle Bin and shows the next one.
* **Ctrl+Z** undoes the last rotation, deletion or copy.
* **Space** or **Esc** closes the viewer and selects the photo you stopped on.

The buttons fade away when the mouse is still. Videos are skipped; they have their
own [player](#playing-videos-and-music). HEIC, AVIF
and raw photos need Windows' own extensions for them, from the Microsoft Store.

## Playing videos and music

Select a video or a song and press **Space** or **Enter**, double-click it, or
choose **Play** in the right-click menu.

A **video** plays in a window of its own:

| Key | What it does |
| --- | --- |
| Space, or a click on the picture | Play or pause |
| ← and → | 10 seconds back, 30 seconds forward (5 with Shift) |
| ↑ and ↓, or the mouse wheel | Volume |
| Shift+wheel | Moves through the video |
| F, Enter or a double-click | Full screen |
| N and P | Next and previous video in the folder |
| [ and ] | Slower and faster |
| C | Subtitles |
| R, M, T | Repeat, mute, trim |
| Esc | Leaves full screen, or closes |

**Music** plays in a bar below the panes and goes on to the next song in the
folder. Space on the song that's playing pauses it.

* **Only some files:** select several, and they play one after another.
* **Media keys** on the keyboard work while something is open in the player.
* **Subtitles:** a `.srt` or `.vtt` file that starts with the video's name shows by
  itself. The **CC** button also lists the ones inside the video, and opens other
  files. Subtitles made of pictures, as on DVDs and Blu-rays, can't be shown.
* **Formats Windows can't play** need FFmpeg (see [Updates](#updates)). DualPane
  makes a temporary copy that Windows can play, and deletes it afterwards.
* **Deleting or moving** a file that's playing stops it first.

To open videos and music in DualPane from other apps too, choose **⋯ > DualPane as
Windows' player**. It adds DualPane to Windows' list of players and opens Windows'
settings, where you make the choice. The same place removes it from the list. This
is the only thing DualPane writes to the registry, and only if you ask. Files
opened this way play without the panes; so does `DualPane.exe --play "video.mp4"`.

The file types you chose DualPane for get its icons: a coral music note for songs
and a purple film strip for videos. Videos you chose it for before version 3.39.3
have the music note until you choose it once more.

To keep your usual player for double-clicking and Enter, clear **⋯ > Play videos
and music in DualPane**.

## Copying text from pictures

Right-click a picture and choose **Copy text from picture**, or press
Ctrl+Shift+T. A window shows the picture with the text in it beside it.

* **Copy a part:** click a word in the picture, drag over several, or
  double-click for the whole line. Or select in the text. Then **Copy selected**
  or Ctrl+C.
* **Copy all** copies everything, and **Save as text file** saves it.
* **Missed something?** Drag a box around it in the picture. DualPane reads that
  part again more closely and puts it where it belongs in the text. If it can't be
  read, such as fancy lettering, a small box beside it asks you to type it. The
  heart button types a ♥.
* **Fix mistakes** in the text before copying. The picture isn't changed.
* **Several pictures:** select them first. Their text comes in one list, each
  with its file's name above it. The arrows go through the pictures.

It uses the text reader that's part of Windows. The pictures stay on this PC. It
reads the languages you've added in Windows, and works best with print, signs
and screenshots. Handwriting and blurry or dark photos are harder.

## Archives (ZIP, 7z and RAR)

Double-click a ZIP, 7z or RAR file, or select it and press Enter, and it opens
right in the pane, like a folder. TAR, GZ, BZ2, XZ, ZST and CAB files, archives
in several parts (`.part1.rar`, `.7z.001`) and archives inside archives work
too. The path bar goes on into the archive, and Back and Up take you out again;
so does Esc.

* **Extract all to ...** unpacks it into the other pane's folder (F7).
  **Extract here** unpacks it next to the archive. With files or folders
  selected, only those are extracted. An archive with several things at the top
  gets a folder of its own, so they don't end up between your other files.
* Or drag files out of the archive, to the other pane or to another program, or
  copy (Ctrl+C) and paste them.
* You can also extract without opening it: right-click one or more archives and
  choose **Extract to ...** or **Extract here**.
* If a name is already taken, DualPane [asks what to do](#when-names-clash), as
  it does when copying. Extracting is in the [history](#history), so you can
  undo it.
* Double-click a file to look at it. That opens a temporary, read-only copy, so
  to change a file, extract it first. The [preview](#preview) works too.
* Typing in the search box filters what's in the open folder; Enter also looks
  in the folders below it.
* If an archive has a password, DualPane asks for it and remembers it only until
  you leave the archive.

DualPane can't change an archive that's already there. To do that, extract it and
make a new one, or use NanaZip; it and the other programs you have are still in
the right-click menu and under **Open with**.

### Making archives

Right-click files or folders and choose **Compress to ZIP or 7z**. For files from
several folders, collect them in the [basket](#basket) and click **Compress**
there.

* **Format:** a ZIP opens everywhere. A 7z is often smaller, but takes longer to
  make and needs an app such as DualPane, NanaZip or 7-Zip. DualPane remembers
  which one you used last.
* **Save in:** this pane's folder or the other pane's.
* **Password** (optional): the files are encrypted with AES-256. A 7z hides the
  names of the files too; in a ZIP they can still be seen. File Explorer can't
  open a ZIP like that, but DualPane, NanaZip and 7-Zip can. If you forget the
  password, nobody can get the files out.
* If the name is taken, the new archive gets a number, like `Trip (2).zip`. The
  same goes for files with the same name from different folders. Nothing is
  overwritten.
* Files that can't be read, such as one another program is using, are left out,
  and DualPane says which. So are links to other places.
* Your files stay where they are. The new archive is in the
  [history](#history), so you can undo it.

A file name in an archive can't make DualPane write outside of the folder you
extract to. Links in an archive can lead somewhere else, so those are left out,
and DualPane says so. Files from a downloaded archive are marked as downloaded
too, so Windows still warns you about programs.

Opening and making archives uses parts of [7-Zip](https://www.7-zip.org) by Igor Pavlov,
which are licensed under the GNU LGPL and the unRAR license restriction (see
`7-Zip-LICENSE.txt` in the ZIP file).

## PDF pages

Right-click PDFs or pictures. The menu shows the choice that fits:

* **Combine PDFs**, with several PDFs selected, or **Combine into a PDF** if
  there are pictures too. Every page is shown, grouped by file. Drag a file by
  its bar, or a single page, to change the order.
* **Edit PDF pages**, with one PDF: change the order, rotate or remove pages,
  or add another PDF or pictures.
* **Make a PDF**, with pictures: one page for each.

Click pages to pick them; Shift+click picks all up to there. Then you can
rotate, remove or drag them together, or save just those as a new PDF. **Undo**
(Ctrl+Z) takes back the last change. With the keyboard, the arrow keys go from
page to page, Space picks one, Ctrl+Left and Ctrl+Right move it, and Delete
removes it.

* The new PDF is put next to the first file, and your files stay as they are.
  For one PDF, the arrow next to **Save a copy** can replace the original
  instead; the old one goes to the Recycle Bin. New PDFs are in the
  [history](#history), so you can undo them.
* Pages are copied as they are: text stays sharp and searchable, and photos in
  JPEG format aren't compressed again. Where a photo was taken isn't copied
  into the PDF.
* If a PDF has a password, DualPane asks for it. The new PDF gets it too.
* A signed PDF isn't signed anymore after its pages have changed. DualPane tells
  you first.
* You can't change the words on a page.

The pages are drawn by the PDF reader in Windows, and nothing leaves your PC.
Making PDFs uses parts of [qpdf](https://qpdf.org) (Apache License 2.0) and
[zlib](https://zlib.net) (see `qpdf-LICENSE.txt` in the ZIP file).

## Converting files

Right-click files and choose **Convert to**. The list shows only formats that
fit what's selected; with different kinds of files selected, each kind gets
its own submenu. The originals aren't changed, and the converted copies go to
the **other pane's folder** (or the same folder, if you turn off **Put copies
in the other pane**). A name that's taken gets (2), (3) and so on. A small
panel at the bottom right shows progress, with a Cancel button, and the new
files are selected when it's done.

| Files | Can become |
|---|---|
| Pictures (JPG, PNG, HEIC, WebP, GIF, BMP, TIFF, ...) | JPG, PNG, WebP, HEIC, GIF, BMP, TIFF |
| Videos (MP4, WebM, MKV, MOV, AVI, WMV, ...) | MP4, MKV, WebM, MOV, a GIF animation, or just the sound as MP3, M4A or WAV |
| Sound (MP3, M4A, WAV, FLAC, OGG, WMA, ...) | MP3, M4A, WAV, FLAC, OGG, WMA |
| Word documents | PDF, DOCX, DOC, RTF, ODT, TXT |
| Excel workbooks | PDF, XLSX, XLS, CSV (one sheet), ODS |
| PowerPoint presentations | PDF, PPTX, PPT, ODP |

The same menu has **Picture size** (the longest side, from 800 to 3840
pixels), **Video size** (1080p, 720p or 480p) and **Quality** (Best,
Balanced or Smaller files). DualPane remembers them.

* **Pictures** are converted by Windows itself. Photos from phones are turned
  the right way up, and transparent areas become white in formats without
  transparency (JPG, BMP, HEIC). Saving HEIC needs Microsoft's free "HEIF
  Image Extensions".
* **Sound and video** (and WebP pictures) are converted by
  [FFmpeg](https://ffmpeg.org/), which comes with DualPane as `ffmpeg.exe`.
  If it isn't there, DualPane offers to download it from the latest release.
  [Updates](#updates) keeps it current. A copy of FFmpeg installed elsewhere
  (for example with `winget install ffmpeg`) is used too.
* **Word, Excel and PowerPoint files** are converted by the Office apps
  installed on the PC, out of sight, with macros turned off. These choices
  only appear when Office is installed. Files that need a password aren't
  converted.

FFmpeg is licensed under the GPL version 3; `FFmpeg-NOTICE.txt` and
`FFmpeg-LICENSE.txt` in the zip say where its source code is.

## Resizing pictures

Right-click one or more pictures and choose **Resize pictures** to make smaller
copies for email or sharing: **Small** (800 pixels on the longest side),
**Medium** (1280), **Large** (1920) or **Extra large** (3840). The originals stay
as they are, and the copies are named like `photo (smaller).jpg`.

* They stay the same kind of file, except for HEIC, AVIF and JXR (which become
  JPG) and TGA (which becomes PNG), so that they open everywhere. GIFs can't be
  resized.
* The date a photo was taken is kept in JPG copies. Where it was taken is left
  out.
* A picture that's already that small is skipped.

## Trimming and editing videos

Right-click a video and choose **Trim or edit video** to cut off its start or
end, turn or crop it, change its speed or sound, or make it small enough to
send. The original always stays as it is: DualPane saves a copy, named like
`clip (trimmed).mp4` or `clip (edited).mp4`.

* **Cut something out** by dragging across it on the timeline. It turns red and
  is left out of the copy; Play skips it. Cut out as many parts as you like.
  Drag the sides of a red part to adjust it, and click its **×** to put it back.
* **Make the video shorter** by dragging the two ends of the timeline. Or play
  the video and click **Start here** and **End here** at the right moments.
  With the keyboard, Left and Right move by a tenth of a second (with Shift, a
  whole second), Space plays and Delete puts back the cut you're at.
* **Undo** (Ctrl+Z) takes back the last change, **Start over** all of them, and
  Esc cancels what you're dragging.
* **Save picture** saves what's shown as a photo, turned and cropped like the
  video, named like `clip (picture).jpg`. Pause at the right moment first, or
  move there with the arrow keys.
* **Rotate** turns the picture a quarter to the right with each click, and
  **Flip** mirrors it.
* **Crop** keeps part of the picture: any shape, square, wide (16:9), tall
  (9:16) or photo (4:3). Drag the box to move it and its edges or corners to
  change its size. With the keyboard, the arrow keys move the box, and with
  Shift change its size.
* **Speed** goes from ¼× for slow motion to 4× for fast forward.
  Voices keep their pitch.
* **Volume** makes the sound softer or up to three times as loud, and can fade
  it in and out. The preview can't play louder than the original; the saved
  copy is louder.
* **Size** says how to save it:
  * **Same quality** is quick, and the picture loses nothing. These cuts can
    only start at certain points of a video, often a second or two apart, so it
    may start a little earlier than you picked. DualPane shows where it will
    start. It works with MP4, M4V, MOV, 3GP, MKV and WebM, also when changing
    the volume or (except for MKV and WebM) rotating.
  * **Exact cut** starts right where you picked, and takes longer to save.
    Flipping, cropping and changing the speed always save it this way, called
    **Original size** then.
  * **1080p**, **720p** and **480p** make it smaller.
  * **Fit in 100, 50, 20 or 10 MB** makes sure it isn't larger than that. 20 MB
    is small enough for most email. Longer videos get blurrier, and DualPane
    says so if one is too long to fit.
* **Keep the sound** can be turned off, and **Put it in the other pane** saves
  the copy there instead of next to the original.

Videos that Windows can't play, such as some HEVC and WebM files, take a moment
to get ready the first time you click Play. This uses
[FFmpeg](#converting-files), like converting does.

## Joining videos

Select two or more videos, right-click them and choose **Join videos** to put
them one after another in a single new video, named after the first one, like
`clip (joined).mp4`. The originals stay as they are.

* **Put them in order** by dragging them, or with **Move up** and **Move down**.
  **Order** sorts them by name or with the oldest first, or turns the order
  around. With the keyboard, Ctrl+Up and Ctrl+Down move a video and Delete
  leaves it out. Double-click one to play it.
* **Same quality** is quick and loses nothing. It's there when the videos were
  all saved the same way, like clips from one camera with the same settings.
* **Original size** is used for other videos. It takes longer, as they're all
  saved again. The first video decides the shape: videos of another shape get
  black bars.
* **1080p**, **720p**, **480p** and **Fit in 100, 50, 20 or 10 MB** make it
  smaller.
* **Keep the sound** and **Put it in the other pane** work as in trimming.
  Videos without sound are silent in the joined one.

## Checksums and comparing files

Right-click files and choose **File tools > Checksum and compare**:

* **Copy SHA-256** puts the file's checksum on the clipboard. With several
  files selected, it copies a list with each file's name.
* **Verify copied checksum** checks a download. Copy the checksum from the
  website first; DualPane finds it in the copied text and works out which
  kind it is (MD5, SHA-1, SHA-256, SHA-384 or SHA-512). If you copy a whole
  list, it uses the line with the file's name.
* **Compare** tells you whether two files are identical, byte for byte. Select
  one file in each pane, or two in the same pane. It stops at the first
  difference, so files that differ usually answer right away.

Large files show progress and can be cancelled.

## What's using this file?

When Windows says a file is open in another program, right-click it and choose
**What's using this file?** DualPane lists the programs that have it open. It
works for folders too: it checks the files inside (the first 5,000) and shows
which ones are open.

When you move files to the other pane, DualPane checks this first. If a program
has one open, **Close and move** closes the program (letting you save) and then
moves the file. **Move the rest** leaves the open files where they are. If
renaming several items leaves something behind because it's in use, the list
comes up by itself too.

* **Close program** asks the program to close, as if you had clicked its X, so
  it can ask you to save first. It closes the whole program, not just the file.
* **End now** stops a program that has no window or won't close. Anything you
  haven't saved in it is lost, so DualPane asks first.

DualPane doesn't close Windows' own programs and services, or Windows Explorer,
which also runs the desktop. It isn't allowed to close programs that run as
administrator.

Windows can't say which program has a *folder* itself open (often a terminal
that is in that folder), or whether another computer has a file on a network
drive open. DualPane's own preview lets go of a file when you move it or check
what's using it.

## Finding duplicate files

**⋯ > Find duplicate files** looks for identical files in the open folder and
the folders inside it, or in both panes together. It's on the right-click menu
too:

* **Find duplicates in it** (a folder) looks in that folder.
* **Find duplicates in these** (several items, for example after Ctrl+A)
  compares the selected files with each other, and with what's in the selected
  folders.
* **Find copies of this file** (one file) looks for copies of it in the open
  folder and the folders inside it.

Files are compared by what's in them, not by
name: first their size, then both ends, and then the whole file (SHA-256).

The list shows the files in groups, with the most wasted space first. Check the
copies you don't need, or let **Select** do it: all but the newest, all but the
oldest, or the copies in one of the two panes. **Move to Recycle Bin** removes
them.

* Nothing is selected until you do it, and one copy of each file always stays.
  DualPane checks again right before removing anything, and leaves files that
  changed in the meantime.
* Network drives and USB sticks have no Recycle Bin. DualPane tells you, and
  only deletes files there for good if you say so.
* It leaves out hidden files and folders, Windows' and programs' own folders,
  empty files, and files that are only online (OneDrive), which it would have
  to download. Two names for the same file on disk (hard links) don't count as
  duplicates.

## Cleaning up a folder

**⋯ > Clean up folder** tidies the open folder, such as Downloads. You can also
right-click an empty spot in it, or another folder (**Folder tools > Clean up
folder**). It only looks at what's right in the folder, not inside the folders
in it.

**1. Throw away** lists what you may not need anymore. Untick what you want to
keep; the blue button moves the rest to the Recycle Bin.

* **ZIP files you already unpacked** (7z, RAR and TAR too, if they have
  checksums): only if every file in them is in the folder next to them, with the
  same contents.
* **The same file twice**, compared by what's in the files. The one without
  "(1)" or "Copy" in its name stays, or else the one with the shorter name.
* **Old installers**: setup programs that have been there for over a month.
  Programs that run as they are, such as DualPane, aren't listed.
* **Empty folders and unfinished downloads**: folders without a single file, and
  downloads that stopped over a week ago.
* **Old screenshots**, with a small picture of each: pictures whose name starts
  with "Screenshot". Click **Older than 7 days** to choose 1, 30 or 90 days, or
  all of them (just for that time).
* **Large and old**: over 100 MB and there for over 6 months. These are never
  ticked for you.

**2. Sort the rest** moves pictures, videos, music and documents to your own
folders for those, and archives to a folder "Archives" if you tick that. Click
where files go to choose another folder, or to leave them where they are. Files
from the last 7 days stay; you can change that too. In a folder inside Pictures,
such as Screenshots, pictures stay where they are unless you choose a folder.

* Nothing changes until you click a blue button, and [History](#history) can undo
  both steps.
* DualPane checks everything again right before it removes anything.
* It leaves hidden files, files that are only online (OneDrive), and your Quick
  Share folder alone, and refuses folders that belong to Windows or programs. If
  a folder looks like a program's or a project's, nothing is ticked for you.
* On network drives and USB sticks there's no Recycle Bin. Nothing is ticked
  there, and DualPane asks before it deletes anything for good.

## Folder sizes

**⋯ > Folder sizes** shows what takes up the space in the open folder, with the
largest first and a bar for each item's share. Right-click a folder or a drive
and choose **Folder tools > Folder size** to look at that one, or select several items and
choose **Sizes of these** to compare them.

Double-click a folder (or press Enter) to see what's in it, and use **Up** (or
Backspace) to go back; that doesn't measure again. **Show in pane** opens the
place where the selected item is.

* Hidden and system files count too. Folders that Windows doesn't let DualPane
  look in are mentioned below the list.
* Files that are only online (OneDrive) take no space on the PC, so they count
  as nothing.
* Links to other folders aren't followed. A file with several names on the disk
  (a hard link, common in the Windows folder) counts once for each name, as in
  File Explorer.

## Finding similar photos

**Find similar photos** shows photos that look alike next to each other, such
as several shots of the same scene, so you can keep the best one. It also finds
smaller, edited or converted copies of a picture, which the duplicate finder
doesn't: that one only finds identical files.

Choose it on the ⋯ menu or by right-clicking an empty spot to look in the open
folder or in both panes, with the folders inside them. Right-click some photos
or a folder to look only there, or a single photo to find others like it in the
open folder.

Click the photos you don't need, or **Keep only the best** above a group.
Double-click a photo to see it at full size. **Move to Recycle Bin** removes
those you picked, and Ctrl+Z puts them back. Nothing is picked until you do, and
at least one photo of each group always stays.

* **Best** marks the sharpest of the largest photos. DualPane can't tell who is
  smiling or has their eyes closed, so have a look yourself.
* **Match** sets how alike photos have to be: the same picture, similar shots,
  or loosely alike. Photos taken within a minute of each other may differ a
  little more.
* **Select** picks all but the best, the newest or the oldest of each group.
* Videos, cameras' raw files and pictures that are only online (OneDrive) are
  left out.
* Everything happens on your PC.

## Sorting photos by date

**Sort photos by date** moves photos and videos into folders by when they were
taken, such as `2026\December`. Choose it on the ⋯ menu or by right-clicking an
empty spot to sort the photos in the open folder (not those in the folders
inside it). Select some photos and right-click them to sort only those, or
right-click a folder to sort what's in it.

You see the whole plan first: each file, its date, where the date comes from,
and the folder it goes to. Uncheck what should stay. Nothing moves until you
choose **Move them**, and one Undo (Ctrl+Z) puts everything back.

* **Folders** picks the kind of folder: `2026\December`, `2026\12 December`
  (which keeps the months in order), `2026-12`, one per day, or only the year.
* **In** makes the folders in this folder or in the other pane's.
* The date is the one the camera saved in the picture. Without one, it's the
  date in the name (`PXL_20261218_...`, `IMG-20261217-WA0003`, `Screenshot
  2026-12-17 ...`), and otherwise the date the file was last changed. Turn off
  **Use file dates if there's no other** to leave those files alone. For
  videos, the date in the name comes first.
* If a folder already has a file with the same name, the new one gets a number.
  Nothing is replaced.
* Pictures that are only online (OneDrive) aren't downloaded: only their name
  and file date are used.

## Terminal

**Ctrl+`** (the key left of 1) opens the active pane's folder in a terminal, and
**Ctrl+Shift+`** opens it as administrator, after Windows asks you.

**⋯ > Open in Terminal** lists the terminals on the PC: Windows Terminal,
PowerShell 7, Windows PowerShell, Command Prompt and Git Bash. **Ctrl+` opens**
there picks which one the shortcut uses. Right-clicking a folder has **Open in
Terminal** too, for that folder.

Windows doesn't show mapped network drives (like `N:`) to programs running as
administrator, so an administrator terminal may not be able to open a folder on
one.

## Updates

**⋯ > Updates** checks GitHub and shows two things: DualPane itself, and FFmpeg,
the program it uses for sound and video. Update either one, or click **Update
both**. The size of each download is shown, because FFmpeg is a large one (about
160 MB) and DualPane a small one.

DualPane also checks a few seconds after it starts. If there's something new, an
**Update to 3.x** or **Update FFmpeg** button appears in the top row; nothing pops
up. If you look at an FFmpeg update and leave it, the button doesn't come back
for that one, but the update stays under **⋯ > Updates**. To turn the check off,
clear **Check for updates when DualPane starts** in that window.

There's a new build of FFmpeg nearly every day. DualPane only offers one if it's
a newer version, or if yours is at least a month older. It only replaces the
FFmpeg that came with it or that it downloaded. A copy you installed another way,
such as with `winget`, is shown as your own and left alone.

Both come from this repository's latest release and are checked before they're
used: the SHA-256 checksum GitHub lists for the file and its size, and for
DualPane also its version. DualPane then replaces itself and restarts, keeping
your folders, favorites and settings. If a download fails or is cancelled, you
keep what you had.

If DualPane is in a folder Windows protects, such as Program Files, it can't
replace itself there; it offers the download page instead.

The check sends GitHub only an ordinary web request, with "DualPane" and its
version as the program name.

## Settings

DualPane keeps its settings in `DualPane.ini` next to the .exe. If that folder
can't be written to, it uses `%APPDATA%\DualPane\DualPane.ini` instead. It
remembers each pane's folder, the window position and size, the divider
position, the active pane, your favorites and pairs, recent folders, the Quick
Share button's folder, the terminal Ctrl+` opens and the Convert to choices.

To show a navigation pane (the folder tree) in each pane, choose
**View > Navigation pane**. DualPane remembers it.

You can also start it with folders: `DualPane.exe "C:\Left folder" "D:\Right folder"`.

## Building

DualPane is written in C++. The only things it needs beyond Windows itself are the
source code of 7-Zip, to open archives, and of qpdf and zlib, to make PDFs: the
build gets a fixed version of them from GitHub the first time and builds them
into the program. (The release workflow also
downloads FFmpeg's Windows build to ship alongside it.)

On Linux, or on Windows with [MSYS2](https://www.msys2.org/), install the
MinGW-w64 toolchain and run `./build.sh`. The result is
`build/DualPane.exe`.

The programs in `tests` check finding and closing programs, finding
duplicates, adding up folder sizes, opening archives and making PDFs. They need a real Windows PC, so the Test workflow on GitHub runs
them.

To redraw the icon (needs Python with Pillow):
`python3 tools/make_icon.py src/dualpane.ico`

To redraw the icons of songs and videos (needs Node.js with Playwright):
`node tools/make_media_icons.js src`
