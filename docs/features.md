# Features

← Back to [the README](../README.md) · [Changelog](../CHANGELOG.md) · [Right-click menus](context-menus.md) · [Install guide](install.md)

![A Kestrel window on the Pictures folder: the toolbar, the path bar, the sidebar with places, bookmarks and drives, and the pictures as thumbnails with a folder's preview mosaic](screenshots/browser.png)

![The right-click menu on a file: Open, Open With, Cut, Copy, Move To, Copy To, Duplicate, New Folder with Selection, Rename, Copy Path / Name, Star, Pin, Links & Shortcuts, Compress, Create Checksum File, Encrypt, Send To, Move to Trash, Delete Permanently and Properties](screenshots/context-menu.png)

**File management**
- Tabs, back/forward history, a clickable path bar (Ctrl+L to type a path), and a sidebar.
- Follows the desktop's theme: light or dark, accent colour, fonts and icons, including switching while Kestrel is open. On GTK desktops the theme's own look needs `qt6-gtk-platformtheme` (see [Dependencies](dependencies.md)); the dark style is followed without it too.
- **Other apps' Open and Save dialogs** (a browser's "Save image as", Flatpak and Snap apps, and GTK 4 and Qt apps that use the desktop portal) open as a Kestrel window, with the file name, the file type and Save/Open at the bottom, once you've run `./install.sh --default` (see [Build / install](install.md#build--install)).
  - **The same settings as Kestrel's windows:** the thumbnails and folder previews come from the same caches (separate caching and private mode included), and every preference applies, also one changed in Preferences while the dialog is open. Only its view is its own (Preferences → Windows: view, icon sizes, hidden files, sidebar, info panel), following the main windows' until you change it there.
  - **Free names, as browsers give repeated downloads:** when a Save window's folder already has a file of the suggested name, the name becomes the next free one (`photo.jpg` → `photo (1).jpg`, then `(2)`…), in each folder you go to; where the original is free it comes back. A name you type or a file you pick is yours and stays as it is (Kestrel asks before saving over a file). Saving several files at once gives each one a free name the same way.

  ![A Save window from another app, as Kestrel shows it: the Pictures folder, and at the bottom the file name, already made free (harbour (1).jpg, since harbour.jpg is there), with Cancel and Save](screenshots/file-chooser.png)

  - **Save locations:** Preferences → Windows can have a Save window start on an Overview of its own, which shows first the folders you keep for saving (Downloads, a project folder…). They're only for Save windows: adding one doesn't star or bookmark it. Add them with **Add Folder…** on that page (or in Preferences), and right-click one to move it earlier or later or to remove it. An app saving over an existing file still opens in its folder, and Open windows start where the app asks.
- The sidebar shows standard places, your GTK bookmarks (shared with GNOME Files), mounted drives and connected phones, with an unmount option. Unmounting a drive you're browsing (from Kestrel or anywhere else) moves that tab to the Overview, with the folder kept in Back; the same when a network share or phone you're in is disconnected. Drives aren't polled: Kestrel hears from the kernel when one is mounted or unmounted, reads a disk's size from the system without asking the drive, and asks for free space only when you open a folder or a job ends.
- **Mounts** in the sidebar lists the mounts GNOME Files shows that aren't drives of their own: ZFS datasets, FUSE mounts (sshfs, rclone, gocryptfs…) and other mounts in your home folder, and network shares (SMB, SFTP, FTP…) connected through the desktop. Each says what it is when you hover over it, and its right-click menu can unmount it. Recently used servers that aren't connected show greyed: click one to connect, or right-click → **Remove from Recent Servers**.
- Drag sidebar entries to reorder them within a section, drag a section header to move the whole section, and click a header to collapse it.
- **Drop files onto the sidebar.** Files and folders dragged onto a drive, bookmark, mount, user folder or other place there go into it, as a drop onto a folder does: moved when it's on the same drive, copied onto another, with Ctrl (copy), Shift (move), Ctrl+Shift (link) or Alt (a menu), as a job you can undo. That works for files dragged from other apps too (a browser, the desktop). The entry is highlighted while you drag over it, with what dropping does said under it ("Move to Documents"); rest on it a moment and it opens, so you can go on into a folder there.
  - Onto **Trash**: Move to Trash. Onto **Starred**: they're starred, and stay where they are.
  - Onto a phone, network share or recent server that isn't connected: it's connected first, then they go there (if it can't be, Kestrel says so). Onto a RAM disk that isn't in memory: it's brought back first.
  - **Recent** and the **Overview** take no files, nor does a bookmark whose folder is gone or a drive mounted read-only: the pointer shows it, and the hint says why.
- Right-click a bookmark → **Edit Bookmark…** to change its name and location (with a folder picker), or remove it or move it up and down.

  ![Edit Bookmark: the bookmark's name and its location, with Browse…](screenshots/edit-bookmark.png)

- Grid and list views, sorting, hidden files (Ctrl+H). In the grid, an item is its icon (a picture's own shape) and its name: the highlight fits around them, and a click or right-click elsewhere in its cell is the folder's empty space (New Folder, Paste…); a selection rectangle picks the items it touches.
- **A sort for each folder.** Changing the sort (the column headers or the Sort menu) changes it for that folder
  only, which keeps it. Folders that were never sorted use the default: **Sort → Set as Default** makes the current
  sort the default. **Sort → Apply to Subfolders** gives every folder below this one the same sort.
- **Group by Period / Group by Day** (Sort menu). The items go under date headers, newest first: by period (Today,
  Yesterday, Earlier this week, Last week, Earlier this month, Last month, Earlier this year, then each year) or one
  per day. Inside each group they keep the chosen sort, so you can group by date and sort by name, size or type. Click
  a header (or press Enter on it) to collapse its group. A long group can be collapsed without scrolling back up to
  its header: click the **Collapse …** line at its end, press **Ctrl+Left** on any of its items (Ctrl+Right expands
  it), or right-click an item → **Collapse This Group**; the view stays on its header. **Collapse All Groups** and
  **Expand All Groups** are in the Sort menu and on empty space's right-click menu. **Date to Group By** picks the date: modified, created, or
  taken (a photo's EXIF, a PNG's Creation Time, an MP4 / MOV video's header; read in the background, falling back to
  the date created). Also in search results, Starred, Recent and Trash; kept per folder, like the sort.

  ![The Sort menu: Name, Size, Type, Modified, Ascending, Descending, Pinned & Starred First, Group by Period, Group by Day (highlighted), Date to Group By, Set as Default, Apply to Subfolders](screenshots/sort-menu.png)

  ![Pictures in the list view grouped by day: a header for today, yesterday and each earlier day, each with a Collapse line at its end](screenshots/group-by-day.png)

- While a search runs, a thin progress bar shows under the search bar (and "Searching…" in the view until something is found); a search that finds nothing says **Nothing found** in the view itself (with the reason when something went wrong, such as a regular expression that doesn't parse), never in a window.
- Search the current folder by typing to filter, or search subfolders recursively. Wildcards are supported.
- **Search filters:** the search bar's **Filters** button adds a row to find by type (images, videos, audio, documents, archives, folders), size (larger or smaller than) and date (today, this week, this month, this year, or between two days; modified or created), with or without a name, in this folder or with its subfolders. They're kept for the session, in every tab and window; **Clear** empties them.
- Cut, copy and paste work with GNOME Files' clipboard. Paste as link and pasting image data are supported. Copied files are forgotten once pasted (like cut ones), so an old copy can't be pasted again by mistake.
- Drag and drop:
  - Ctrl copies, Shift moves, Ctrl+Shift creates a link, and Alt asks what to do.
  - With no key held, a drop moves files on the same drive and copies them to another drive.
  - The folder under the pointer is highlighted, so you can see where the files will go.
  - Between tabs: hold the files over another tab for a moment and it opens, so the drag can go on into its folder or a
    folder there; drop them onto the tab itself to put them in its folder (the Trash's tab: Move to Trash). The
    Overview, Starred, Recent and search results' tabs open, but take no drop there.
- File operations run on background threads, so the window stays responsive even with tens of thousands of files. Copy, move, duplicate, move to trash, permanent delete, restore, empty trash, compress and extract show their status and a progress bar in the status bar at the bottom of the window, with ✕ to cancel. When several run at once, the bar shows the oldest with "+N more" (hover to see them all). Operations running in your other Kestrel windows are counted too ("+N in other windows"), or shown when this window has none; ✕ on one of those asks its window to cancel it, and 🛡 marks admin-session jobs. Closing a window while operations are running asks whether to stop them or keep going.
- If a name already exists when copying or moving, you can merge (folders), keep both, skip, or replace. Nothing is replaced unless you tick the box for it: Replace can't be clicked for a file until you tick *Allow replacing the file there*, and Enter gives the answer that keeps everything (Merge for a folder, Keep Both for a file).
- **Merging a folder keeps every file.** A folder is never merged into a folder that contains it (a `1` inside `1` pasted one level up): Kestrel refuses with a message, since that merge would have put files into the very folder being moved and then deleted them with it. A file with the same name as one already in the folder is put beside it with a number: `1.jpeg` arrives as `1-(1).jpeg`, or `1-(2).jpeg` if that's taken too (`.tar.gz` and its kind stay whole: `a-(1).tar.gz`). Folders with the same name inside are merged the same way. Tick *Replace files with the same names instead* to have the merge replace them (they're lost for good).
- **Or merge by contents.** Tick *Compare files with the same names by their contents* in the File conflict window, or set Preferences → Files → Copying → *When merging, a file whose name is taken* to compare contents for every merge. A file whose name is taken is then compared with the one there by SHA-256. If they're identical, it isn't copied again, and a move (cut and paste) puts the original in the trash instead of deleting it. If they differ, it goes beside as `name-(1a2b).ext`, the last four hex digits of its own hash (`photo.jpg` → `photo-(9f3c).jpg`). Merging the same folder again finds those copies identical too, so nothing piles up. Links are compared by their targets. With the box ticked, Keep Both for a single file works the same way. Moves retried as administrator do it too; the originals then go to your trash if you're allowed to move them, and are left where they were if not.

  ![File conflict: a file named Budget 2026.csv already exists in Documents; boxes to allow replacing it, to have Keep Both compare the two by their contents, and to apply the answer to all conflicts; Skip, Keep Both (the default), Cancel, and Replace, greyed out until it's allowed](screenshots/conflict.png)

- Trash, permanent delete, and restoring or emptying the trash. The Trash shows everything you've deleted on every drive in one list: your home trash plus the trash folder each drive keeps for files deleted on it (`.Trash-<uid>`, the same as GNOME Files). The Location column shows where each item came from, and Restore, Delete Permanently and Empty Trash work across all of them.
- **Shred with BleachBit:** with [BleachBit](https://www.bleachbit.org) installed, right-click files or folders → **Shred with BleachBit…** overwrites them and then deletes them, so they can't be recovered; **Empty Trash with BleachBit…** (in the Trash and on the sidebar's Trash) does the same to everything in the trash, on every drive. Both ask first, run in the status bar with ✕ to stop, and list anything BleachBit couldn't shred. On SSDs and some file systems, overwriting can't guarantee that every old copy of the data is gone.
- Nothing is replaced until its replacement is complete, and no file appears half-written. Each file a copy or move writes, decompressing a single file (`.gz`, `.xz`, …), compressing over an older archive, checksum files, shortcuts, pasted images and Kestrel's own settings files are written under a hidden name (`.kes-….part`) beside their destination and renamed into place the moment they're complete. A full disk, a cancel or a crash leaves the old version as it was, never a half-written one. (One exception, on tapes: see below.)
- **The system copies the files where it can** (Preferences → Files → Copying, on by default): on a drive that can share data between files (Btrfs, XFS, bcachefs, ZFS 2.2 or later), a copy on the same drive is a clone, instant and taking no extra space until one of them changes; on an SMB3 or NFS 4.2 share, the server copies the file itself, so it doesn't cross the network twice; elsewhere the kernel copies it without passing it through Kestrel. Where neither works, Kestrel reads and writes it itself, as it always does with the setting off and onto tapes, and for files under 64 KB (except on Btrfs), where one read and one write are as quick or quicker. A drive that turns out not to clone (or copy) isn't asked again for the rest of the job. Each is still written under a hidden name and renamed into place, with progress, pause and cancel (between 4 MB pieces; a clone is one step), and the job's log says how many files went which way.
- **Keep extended attributes and ACLs** (Preferences → Files → Copying, off by default): copies (and moves to another drive) also get their originals' extended attributes: the address a browser saved a download from (`user.xdg.origin.url`), tags other apps keep, access control lists (ACLs), and attributes backup tools rely on, for files and folders alike, also in copies made as administrator (which keep security labels too). Where the destination can't hold them (FAT, exFAT, some network and FUSE drives, a tape) the copy goes on without them, and the job's log says once which were left out. Without administrator rights, `security.*` and `trusted.*` attributes are skipped without a word. A move within one drive always keeps everything.
- **Verify copies** (off by default; turn it on for one job in the Jobs window, also while it runs, or for every job in Preferences → Files → Copying): each file copied, or moved to another drive, is read back once it's written and its SHA-256 compared with the original's, which was worked out while the file was read for the copy, so the original isn't read twice (only where the system copied it, or dd onto a tape). Before reading a copy back, Kestrel has it written out to the drive and dropped from memory, so what's checked is what the drive holds. Onto a tape, the files are read back after the whole job, in the order they lie on it, so the drive doesn't wind back and forth (a move: after each item, before its original is deleted). A copy that doesn't match is kept and named in the job's log and its list of failures, to copy again; a move then keeps its original. A clone (same Btrfs or XFS drive) shares its original's data, so there's nothing to read back. Copies made as administrator aren't verified.
- Copying a folder to a new place (from a camera's SD card, say) makes the folder under its own name straight away, and each file shows up in it as soon as it's copied, not when the whole copy is done. Cancelling keeps the files copied so far (Ctrl+Z puts them in the trash). Replacing an existing folder is different: the new one is built beside it and swapped in only when complete, so cancelling leaves the old one as it was. Merges, deletes and moves between drives can't be all-or-nothing either, so each file in them is still handled whole and nothing is lost (a merge replaces nothing there unless you ticked the box for it); extracting directly into an existing folder may leave partial results after a failure or cancel, and files it overwrote are not rolled back.
- A copy, move or extracted file going to a name that was free never replaces something another program saves there in the meantime: that file is kept, and Kestrel says so. Only **Replace** replaces.
- Deleting handles read-only folders you own (common in extracted Windows archives): they're made writable and deleted.
- Copies and deletes never follow a symbolic link inside the folders they work through, so a folder swapped for a link while they run can't send them anywhere else. A delete also stops at another drive mounted inside the folder, instead of emptying it.
- Links and shortcuts:
  - Symbolic links (absolute or relative) and hard links.
  - Link to the Desktop.
  - `.desktop` shortcuts, marked as trusted so they can be launched.
  - **The Link window** (Links & Shortcuts → **Link…**): what the links point to on the left, the folder they go in on
    the right (both browsed as in the file chooser), the links-to-be shown there ghosted and renamable in place. A list
    below collects links from as many folders as you like, with their problems (a name taken, something that isn't
    there, a hard link to another drive); click one to change it. **OK** shows everything that will be made or
    changed, and only then makes it, as one job, undone in one step. A file with several names (hard links) says so,
    and **Find the Other Names** searches its drive for them.

    ![The Link window: on the left the two files the links will point to, on the right the Desktop folder they go in, with the links-to-be ghosted, and below the list of links to make](screenshots/link-window.png)

  - **Edit Link…** on symbolic links (or **Edit…** beside a link's target in Properties): the same window, to point them
    elsewhere, switch between absolute and relative, or rename them. A changed link is made beside the old one and
    swapped in, never deleted first; one changed by another program meanwhile is left alone.
- Rename (F2). Batch rename works with templates (`[Name] ###`, `[Date]`) or find and replace with regex.

  ![Rename File: the name, with only the part before the extension selected](screenshots/rename.png)

  ![Renaming 6 pictures with the template "Coast trip [###]": each file's new name shown beside its old one, Coast trip [001].jpg to [006].jpg](screenshots/batch-rename.png)

- **New Folder with Selection…** (right-click one or more items) makes a folder beside them, named as you choose, and moves them into it; Undo puts them back.
- Duplicate, Move To…, Copy To…, and Compress / Extract (see [Archives](archives.md)).
- **Undo (Ctrl+Z)** for moves, renames (also batch), Move to Trash, and anything created by copy, paste, duplicate, new folder/file or links (undoing those moves them to the trash). The Edit menu shows what will be undone. Permanent deletes, merges into existing folders, archives and admin-session operations can't be undone. Each Kestrel undoes only what was done in it (its own windows); turn on Preferences → *Share undo between all Kestrel windows* to have Ctrl+Z in any window undo the newest action from any Kestrel. The shared history is kept by the tower (see below) and is cleared when the last Kestrel closes.
- **Starred and Recent** in the sidebar. Right-click anything → **Star** (starred items show a ★). Recent lists the desktop's recently used files; files you open from Kestrel are added unless "File History" is off in GNOME's Privacy settings or Preferences → Privacy says not to.
- **Pinned items.** Right-click → **Pin** marks an item in its own folder (a red pin); it isn't added to Starred. **Sort → Pinned & Starred First** puts pinned and starred items at the top of their folder, each group still in the chosen order.
- **Several Kestrels stay in sync.** Each folder opened from another app may start its own Kestrel, so a crash only closes that one. A small background helper, the tower (`kes --atc`, started automatically and gone about 10 seconds after the last Kestrel closes), passes changes between them: saved Preferences, stars, pins, folder sorts, folder colours, covers and preview switches, bookmarks, the sidebar's layout, and cleared preview caches show up in every open window straight away, and every window's status bar also shows the operations running in the others. A newly opened window sees operations already running, and a Kestrel that closes or crashes drops out of the list. With Preferences → *Open folders from other apps as tabs in an open Kestrel window* (off by default), a folder opened from another app, from the terminal (`kes ~/Pictures`) or with "Show in folder" becomes a tab in the Kestrel window you used last, instead of a new window. Starting Kestrel without a folder (e.g. from the app grid) still opens a new window, and a Kestrel started from a conda environment you activated always opens its own. Admin sessions are not shared: each window keeps its own.
- **Search file contents**: the search bar's *File contents* option searches inside files, in the current folder (and its subfolders with *Include subfolders*). **Automatic** uses the desktop's search index (`localsearch`) where it covers the folder (instant), and otherwise reads the files themselves with `ripgrep` (much faster) or `grep`, so external drives, network shares and folders the index skips are searched too; when the index finds nothing (it isn't running, or hasn't got to the folder yet), the files are read after all. Or choose **Search index** or **Read the files** yourself. Reading the files also offers **Regular expression** and **Match case**, skips binary files, and shows the matching line and its number in a *Match* column (the first few in its tooltip); ✕ stops it. Opening a result starts your text editor at that line where the editor allows it (gedit, Geany, VS Code, Kate, Sublime Text, Zed…; GNOME Text Editor has no way to be told one, so it opens the file). Files on a tape or floppy are never read for this.
- **Thumbnails for other files** (PDFs, fonts, audio covers, comics…) come from the system thumbnailers GNOME Files uses. Images and videos keep Kestrel's own fast thumbnailing; a system thumbnailer is only a fallback when an image can't be decoded.
- **Extras GNOME Files offers through extensions:** *Open in Visual Studio Code* (and VSCodium, Cursor, Zed, Sublime Text) and *Open With* for folders; your **Nautilus scripts** (`~/.local/share/nautilus/scripts`) under *Scripts*, with the same `NAUTILUS_SCRIPT_*` variables; **Send To** → Email or Bluetooth; and **Network Sharing…** for folders (Samba usershares, needs the `samba` package).

  ![Network Sharing for the Music folder: share it, its share name and comment, letting others change files, and guest access](screenshots/network-sharing.png)

- Open With: shows recommended apps and lets you set the default app. You can also open a terminal in the current folder or set an image as wallpaper.

  ![Open With for a text file: a search box, the applications that open it, and Always use for this file type](screenshots/open-with.png)

- **UWP wallpapers** (when [UWP](https://github.com/RegulusArms/UWP) is installed):
  - **Set as Wallpaper (UWP)** on an image or video adds it to UWP's library and shows it on every monitor as a new UWP profile named after the file. It starts UWP if needed and opens its editor. Without UWP, "Set as Wallpaper" sets the GNOME background instead.
  - **Add to Selected UWP Monitor** appears while UWP's editor window is open. It adds the file to UWP's library and puts it on the monitors selected in the editor (or adds it to that monitor's slideshow). Press OK in UWP to keep it, just as when you pick from UWP's own library.
- Properties window:
  - **General:** size (recursive for folders), dates, inode, the free space on the drive, and the default app. A folder's size is remembered once counted: it shows at once the next time, with when it was counted ("Calculated 3 days ago (2026-10-21 14:05)"), and **Recalculate** counts it again (a job in the Jobs window). Kestrel's own copies, moves and deletes forget the sizes of the folders they change.
  - **Permissions:** an editable rwx grid plus setuid, setgid and sticky bits.
  - **Image:** image details and a Set as Wallpaper button.
  - **Metadata:** every tag exiftool can read, with a filter. With `exiftool` installed you can also edit the file's metadata, and changes are written straight to the file:
    - **Edit:** double-click a tag to change its value. List tags such as keywords are edited one item per line.
    - **Add Tag…:** a searchable list of the tags this file type supports, with columns for the tag, what it's for, and what it accepts (text, numbers only, date/time, a fixed choice, or true/false). The allowed values are shown for choice tags.
    - **Remove:** delete one or more selected tags.
    - **Clear All Metadata…:** strip everything, optionally keeping the orientation and colour profile so the image looks the same.
    - Greyed-out rows (file system info and values exiftool calculates) are read-only.

    ![Properties of a picture, General tab: its name, type, location, size, dates, inode, the app it opens with and the drive it's on](screenshots/properties.png)

    ![Properties, Metadata tab: every tag exiftool reads, by group, with a filter; the camera's make and model among them; Add Tag…, Edit…, Remove and Clear All Metadata…](screenshots/properties-metadata.png)

    ![Add Tag: a tag to choose or type (Artist, XMP-dc:Description…) and its value](screenshots/add-tag.png)

  - **Wipe Metadata…** (right-click one or more images, with `exiftool` installed) takes out all of their metadata at once: camera details, GPS location, dates, comments and image-generation prompts. The pixels aren't touched. By default the original is kept and a copy without metadata is made beside it (`photo (no metadata).jpg`; Undo moves the copies to the trash). Preferences → Images & Videos can make it wipe the originals instead, with no backup (it asks first), and can turn off keeping the orientation and colour profile. Works on JPEG, PNG, WebP, HEIC/HEIF, AVIF, JPEG XL, GIF and TIFF, not on camera raw files, whose maker notes are needed to develop them. Each image is written whole and then put in place, so a failure or ✕ leaves the image as it was.
    - The tag descriptions and "Accepts" types were written with the help of an AI tool while Kestrel was being made, and may not be completely accurate. They ship as fixed text: Kestrel itself runs no AI. Descriptions outside the common tags are built from exiftool's tag names and categories.
  - **Checksums:** MD5, SHA1 and SHA256, with a field to check against a known checksum, or **Browse…** for a checksum file that lists the file (see [Checksum files](features.md#checksum-files)).

**Jobs: one queue, and the Jobs window**

![The Jobs window: a copy of 4 items to Backup running (147 MB of 1.3 GB at 15 MB/s, a minute left) and two copies waiting for their drives; beside them the running job's steps and its log](screenshots/jobs.png)

- Jobs that read or write drives (copy, move, delete, extract, compress, checksums, shredding) wait for their turn on the drives they use, across every Kestrel window and process, so two jobs never fight over one drive. By drive (the default): jobs on different drives run side by side, jobs on the same drive one after the other, in order. Or one at a time. Or **all at once**, to let it rip: every job starts as soon as it's queued, also on a drive another job is using (paused ones still wait); it's never the default, and is chosen in the Jobs window or Preferences → Files. Jobs sharing a drive then compete for it, which can make them slower overall, and on a tape or floppy makes it seek back and forth. A rename within a drive doesn't wait.
- Click the job progress in the status bar (or ☰ → **Jobs…**, Ctrl+Shift+J) for the **Jobs window**: every job of every Kestrel window, running, waiting and finished, with progress and time left. There's one Jobs window for all of Kestrel: opened from any window (also one of a separate Kestrel, as a folder opened from another app can start), it shows every job wherever it runs, whole, and closes any other that was open. Select one for its steps and its log (the archive tools' live output, passwords masked), with Copy and Save Log…. A copy or move is titled with what it copies and where to, and its log starts with what started it (Paste, Paste Into Folder, a drop, Copy To…, Move To…), in which window and when, from where to where, and how long it waited and for which jobs. If its destination folder was moved or deleted while it waited, it stops with one message saying so, before copying anything. Pause, Resume, Stop (Delete), Start Now, move a waiting job up or down; **Verify copies** for a copy or move of this Kestrel's (see above); Pause All / Resume All; start new jobs paused; choose by drive, one at a time or all at once. Finished jobs stay listed until **Clear Finished**, which forgets every Kestrel's (also those of a Kestrel that has closed, whose logs went with it).
- **Every job says what it's doing**, item by item: what it moved to the trash, restored, hashed, compared, counted or couldn't read, the differences a compare found, the duplicates kept and linked, each step of a copy and how it went; its progress shows the item it's on and, for copies and checksums, the speed. A job that has written nothing to its log for 15 seconds gets a line with the time, how far it is and what it's doing, so even a long count shows how it went; the last line says how it ended and how long it took. None of this slows a job down: progress is made at most 12 times a second, and only when it's shown.
- **Saving the logs** (Preferences → Files → Jobs → **Save each finished job's log**, off by default): each finished job's log is written to `~/.cache/kestrel-explorer/job-logs`, a folder for each day, a file for each job, with its title, how it ended, when it started and ended, its steps and its log, so it's kept after Clear Finished and after Kestrel quits. Logs older than 90 days are deleted, and the oldest days while all of them take more than 100 MB (never today's). `kes-setup --bleachbit` gives BleachBit a **Job logs** option for them, apart from the Cache one.
- Jobs belong to Kestrel, not to the window that started them: closing a window doesn't stop its jobs (another window's status bar shows them), and what a job does once it ends still happens (Move to Trash can still be undone, Apply Sort to Subfolders still sorts them, a message about what failed still shows). Find Duplicates, Disk Usage, Compare With… and Sync To… are windows of their own: they stay open when the Kestrel window they came from closes, and their scans and syncs go on there; closing the tool window itself stops its scan (a sync goes on). Closing the last window while jobs run asks whether to **exit and open the Jobs window** (they go on; Kestrel exits once they're done and the Jobs window is closed) or **stop all jobs and exit**; with the Jobs window open, it just closes.
- Making thumbnails and folder previews shows in the Jobs window's lower part: a job per folder you look at ("Thumbnails: Pictures/2024, 312 of 840"), for its window, with Pause and Stop (what's made stays). Leaving a folder puts its job behind the one you're in now; it goes on when nothing newer waits and stops after 3 minutes (Preferences → Images & Videos), and going back puts it first again. **Thumbnailing** (under the thumbnail list, or Preferences → Images & Videos, for every Kestrel window) chooses when they run: wait while another job uses the drive (the default), one per drive even while it's in use (beside the copies there; the others on that drive wait behind it), or paused (none made until it's switched back; what's made still shows). Tapes and floppies only get previews where allowed. The job buttons sit right under the jobs list, the thumbnail jobs' own under theirs.
- A paused copy stops within a few megabytes (its part file kept aside); a paused extraction or compression pauses its program. Administrator jobs can't be paused.
- Preferences → **Show developer tools** adds ☰ → **Tower…**: the tower's status, the Kestrels checked in, every message it passes on, the queue and the drives in use, and the shared undo list (also `kes --tower-monitor`). Its **Windows** tab shows each of that Kestrel's windows as Qt sees it (size, the minimum and maximum it asks for, state, screen, border) and its recent changes, to copy or save: for a window that misbehaves, compare it with a new one (Ctrl+N).

  ![The Tower window (developer tools), Status tab: the tower is running, its process, uptime and protocol, the Kestrels checked in and the job queue; tabs for Kestrels, Messages, Queue & Lanes, Shared Undo and Windows](screenshots/tower.png)


**Tapes (LTFS) and floppy disks**
- Recognised automatically (a tape by its LTFS mount, a floppy as a removable disk of a few MB), with their own icons in the sidebar and on the Overview, where a tape shows its volume name and LTFS's details.
- Kestrel never waits for them in the window: their size is read in the background, and opening a folder or a checksum file on one doesn't freeze anything, even while another program is using the drive.
- Thumbnails, folder previews, image details, GIF/WebM playback and dates taken aren't read from them (each would make a tape wind or a floppy read for a long time). Right-click the drive → **Show Previews on This Drive** to allow them.
- One job at a time per drive (the job queue above): a second copy waits for its turn. Files are read off a tape in the order they lie on it, with "Positioning the tape" while it winds.
- After a copy to a tape its index is written (also **Write Tape Index Now** on the drive's menu); copying more than 1,000 small files to a tape asks first, since an archive of them is much faster. Unmounting runs in the background, and asks first while a job still uses the drive.
- **No shoe-shining:** copies onto a tape go through a buffer in memory, so the drive keeps streaming instead of stopping and rewinding whenever the source slows down (a seek, many small files, the next file being opened). The buffer is 16 GB where the system can spare it, and otherwise what it safely can: half the memory available at most, never leaving less than 10% of the total free (both set in Preferences → Files → Tapes, which shows the size it would get now, and says when 16 GB is more than the system can spare; 0 lets it use as much as is safe), gives memory back when other programs need it, and streams files far larger than itself (1 TB tarballs). Writing starts once the buffer is full; when the source can keep the drive at its lowest streaming speed or above (set the drive's generation in Preferences), the tape writes at the source's pace, otherwise it waits for the buffer to fill and writes in full-speed runs. The status bar and the Jobs window show "Filling the buffer", how full it is and both speeds; every 5 seconds the job's log gets a line with the time, the tape's speed in those seconds (or that it's waiting for the buffer), the source's, the buffer and how far the copy is, so a drive that slows down shows when and for how long; at the end it says how fast it went and how often the tape had to wait, and says so when the source is too slow for the tape to stream.
- **Kestrel's copy or dd:** copying or moving files onto a tape asks which writes them: Kestrel's copy (the buffer above) or dd, which writes each file straight from the source in 512 KB blocks. A dd job says so in its title in the Jobs window ("Copying 2 items to Backup (with dd)"), which shows dd's command and output as it runs; cancel and pause work as for any job, and a file dd couldn't finish is deleted. "Don't ask again" keeps the choice (Preferences → Files → Tapes → **Write files with**).
- **Other programs asking the tape for its free space** knock it out of streaming: on LTFS each such question is commands to the drive, and it can run at a fraction of its speed for a while after. While a job writes to a tape, Kestrel takes it off GNOME's low-disk-space check (which asks every drive once a minute) and puts it back afterwards. A system monitor that's open (GNOME System Monitor's File Systems tab asks every few seconds) is named in the job's log: close it while the tape is written.
- A new file copied onto a tape is written under its own name straight away, without the hidden part file used elsewhere: on a tape it would protect nothing, since LTFS never gives back the space a failed write used, whatever the file is called. A file of that name that's already there is never replaced, and a cancel or a failed write deletes the half-written file (a crash or power cut in the middle of a file can leave it). Replacing a file on a tape still keeps the old one until the new one is complete, and floppies work like other drives.
- Before writing a file to a tape, Kestrel checks it fits (a write that runs out of tape wastes what it wrote: LTFS never reuses it), and nothing Kestrel shows while it writes (Properties, the info panel, previews) reads files from the tape. Nor does Kestrel ask the drive anything then (its size, its cartridge's health): each question interrupts its writing. That holds for a job in any Kestrel window: a Kestrel asks a tape nothing until it knows the others' jobs, the file chooser Kestrel provides to other apps included. Otherwise it asks its size every 30 seconds and its health every 10 minutes. LTFS writes a tape's index every 5 minutes by default, stopping the drive each time: the tape's Overview card and the copy's log say so when that's how it's mounted, with the option to use (`-o sync_type=unmount`).

**Archives** (details in [Archives](archives.md))
- **Extract Here** and **Extract To…** for 7z, zip, rar (including split `.part1.rar` sets), zpaq, tar with any compression, single `.gz`/`.xz`/`.zst`/… files, and iso, cab, deb, rpm and more.
- **Open as Archive**: a small Kestrel window inside an archive (7z, zip, rar, zpaq, tar and what 7-Zip opens). Its folders are browsed like real ones: icons with thumbnails or a list, zoom, sorting, back, forward and up, and a path bar. Open a file with its app, look at pictures in the image viewer (Space), Copy (Ctrl+C) and paste, or drag items out onto a Kestrel folder, the desktop or another app, and extract single files and folders. Everything it extracts for this is kept in memory, never written to disk, and goes when the window closes. Preferences → Archives can make it open the simple list instead: one tree of everything in the archive.

  ![Open as Archive, the archive browser: a folder inside holiday-photos.7z with its pictures as thumbnails, back, forward, up and the path inside the archive at the top, Extract Here, Extract To…, Extract All… and Test, a filter box and the zoom slider](screenshots/archive-browser.png)

- **Test Archive(s)**: check every file in one or several archives against its checksum without extracting, with one message at the end.
- **Extract All Here** and **Extract All To…** for several archives at once: one job, one ✕, one summary at the end; a split set counts as one archive.
- **Encrypted archives**, including RAR and 7z with hidden file names: Kestrel asks for the password, and asks again if it's wrong. In Extract All the first password typed is tried on the rest, and you're asked again only when it doesn't open one.
- **Remember this password** (opt-in) saves an archive's password in your login keyring (GNOME Keyring, KWallet); a saved password is found again even after the archive is renamed or moved. Preferences can forget them all.
- **Compress…** on any files or folders: 7z, zip, rar, zpaq, tar, tar.gz/bz2/xz/zst/lz/lz4 or a single compressed file, using pigz, gzip, zpaq, zstd, xz, bzip2, lzip, 7-Zip, rar and the other tools you have installed.
- Every option the format supports: program, level, method, CPU threads, password (AES-256; tar archives through gpg, as `name.tar.gz.gpg`), a checksum file made as a tar archive is written, encrypted file names, split volumes (sized by what they fit: a CD, DVD, Blu-ray, FAT32 stick or email, each its exact size, or a size of your own), solid archives, rar recovery records, and extra options for the program, with a live preview of the exact command.
- **Compress to “name.ext”** repeats your last settings in one click.
- Progress, elapsed time and Cancel in the status bar; cancelling removes partial output (extracting straight into an existing folder may leave what was already written).

**Admin session** (details in [Admin session](admin.md))
- When something fails because you don't have permission (copying into `/opt`, deleting files owned by root, renaming in a system folder…), Kestrel offers **Retry as Administrator**.
- You enter your password once. After that, a 🛡 **Admin** indicator shows in the status bar, and further operations that need admin rights run without asking again, until you end the session or it's unused for 15 minutes.
- It covers simple, everyday operations only. Batch renames, extracting archives into system folders and other work where one mistake as root could break the system are left to the terminal and the package manager, on purpose ([why](admin.md#what-it-doesnt-do-on-purpose)).
- Kestrel itself never runs as root.

**Overview (default homepage)**

![The Overview page: the Backup and Photos drives with usage bars, free space and their health, Phones & Cameras, Network with Connect to Server, and the bookmarked folders as cards with previews](screenshots/overview.png)

- Like the old GNOME Files "Other Locations" page:
  - **Drives:** every drive with a usage bar (amber at 75%, red at 90%) and eject/unmount buttons. Unmounted drives can be mounted with a click, and encrypted drives ask for their passphrase. A ZFS pool appears as one card with pool-level numbers.
  - **Phones & Cameras:** connected phones and cameras (see below), or what to do on a phone to connect it.
  - **Network:** connected shares, plus a "Connect to Server" box for `smb://`, `sftp://`, `nfs://`, `ftp://` and similar addresses. Recent servers are remembered.
  - **Bookmarks:** your bookmarks as cards with folder previews. Right-click a card to edit or remove it.
  - **Starred** (off until chosen): your starred files and folders as cards. Click a folder to open it and a file to open it in its app; right-click one to unstar it.
  - **Frequent Folders** (off until chosen): the 12 folders you open most in Kestrel (not in other apps' Open and Save windows). They're counted while the desktop's File History switch (Settings → Privacy) is on, as Recent is, and Preferences → Privacy doesn't turn counting off. Right-click one to remove it from the list. `kes-setup --bleachbit`'s History option deletes the count.
- **Choose what it shows** in Preferences → Overview: tick the sections to show and put them in any order; the card size (small, normal, large); whether the system drive is shown alone, with its other mounts (`/boot`, `/boot/efi`), or not at all; the usage bar; and free space as a size or a percentage.
- **Drive health:** each drive's card shows its health from S.M.A.R.T., as the desktop's udisks reports it (no root needed): "Healthy", or a warning such as "3 bad sectors", with its temperature and how long it has been powered on. A failing drive's card turns red, and a notification says so the first time Kestrel sees it. Click the health line (or right-click → **Drive Health…**) for what the drive reports, in plain words: bad and pending sectors, cable errors, wear, and so on. NVMe drives need udisks 2.10 or later (Ubuntu 24.04 has it). Drives in USB enclosures often don't pass their health through, and show "Health not available". A ZFS pool shows its worst disk. The same line is in a drive's Properties. Preferences → Overview can turn it off.

  ![Drive Health for the Backup drive: Healthy, its model, temperature and time powered on, and what it reports (bad sectors, cable errors, time powered on, temperature), each OK](screenshots/drive-health.png)

- Preferences → General → **Homepage** can be the Overview, your home folder, or any folder or network address. The homepage opens at launch and with the Home button (Alt+Home).

**Phones and cameras**
- iPhones, Android phones and cameras (PTP) appear under **Phones & Cameras** on the Overview page and under Devices in the sidebar, through the desktop's own phone support (gvfs). Click one to connect it; Eject disconnects it. An iPhone has two entries: its photos and videos, and the files its apps share.
- If a phone doesn't show up or won't connect, Kestrel says what to do on it: unlock it and tap "Trust" (iPhone), choose "File transfer" in its USB notification (Android), or switch the camera to photo transfer (PTP).
- Thumbnails come from the phone's own small previews where it has them (an iPhone's photos, Android phones). Otherwise files are read one at a time, images up to 30 MB. Folders on a phone get no preview mosaic, since that would download every file.
- Videos from an iPhone's photos are copied to your computer before they play, because the phone sends the whole file every time it's opened. The status bar shows "Loading from device: … — will launch once ready" with a pulsing bar, and the video opens when it's there. Copies are kept in `~/.cache/kestrel-explorer/device-files`, reused when you open the video again, and deleted after a day.

**Images and galleries**
- Folder icons show a 1–4 image mosaic. If a folder has no images of its own, the mosaic is taken from its subfolders.
- A folder with only videos uses a still from the middle of each video, marked with a ▶ badge.
- Right-click a folder (or empty space in one) → **Previews**:
  - **Generate Previews Recursively** pre-builds every thumbnail and folder preview below it.
  - **Generate Folder Previews** builds only the folder previews, for the folder and the folders directly in it, without making a thumbnail for every file. **Generate Folder Previews Recursively** does the same for every folder below it.
  - **Regenerate Previews**, **Regenerate Folder Previews** and their **Recursively** forms make them again even where they were made before, replacing the cached ones (for previews that look wrong or out of date). Without "Recursively": the folder's own files and its preview, and the previews of the folders directly in it.
  - Each one is a job of its own: it waits for its turn on the drive, shows in the status bar and the Jobs window, and can be paused or stopped (✕). Several can be started at once.
- The **Folder previews** checkbox in the toolbar (Ctrl+Shift+P) turns the mosaics off for speed in large or slow folders. Image file thumbnails stay on.
- If a folder contains an image named `cover`, `folder`, `front` or `poster` (any extension, also hidden as `.cover` or `.folder`), that image is used as the cover. You can also right-click an image and choose "Use as Folder Cover", and "Reset Folder Cover" to undo it.
- Right-click a folder → **Regenerate Preview** rebuilds its mosaic. The ☰ menu has **Clear Folder Preview Cache** and **Delete All Thumbnails…** to free disk space or start fresh.
- Right-click one or more folders → **Folder Colour** to give their icons one of 10 colours (or back to Default, which follows the desktop's accent colour unless you pick a fixed one in Preferences). Only the folder behind the image mosaic changes colour; the previews stay. **Show Image Previews** turns the mosaic off for just those folders (they keep their colour). Both settings are also on the folder's Properties → General tab.
- Thumbnails are generated in background threads and support JPEG, PNG, GIF, WebP, TIFF, SVG and video (with `ffmpeg`). AVIF, HEIC, JPEG XL, PSD and camera RAW also work when `kimageformat6-plugins` is installed (see [Dependencies](dependencies.md)).
- Thumbnails are shared with GNOME Files through the freedesktop cache (`~/.cache/thumbnails`), unless **separate caching** is on (Preferences → Privacy): Kestrel then neither reads nor writes that cache, and keeps the thumbnails it makes in `~/.cache/kestrel-explorer/thumbnails`. Turned off again, the thumbnails kept there are still used until **Delete All Thumbnails…** removes them; new ones go to the shared cache.
- Zoom with Ctrl+scroll or the slider, from 48 to 320 px in the grid (16 to 128 px in the list).
- **Animated GIFs and WebM videos can play right in the file view** (Preferences → *Play animated GIFs* / *Play WebM videos in the file view*, both off by default). WebM files play as silent looping previews of their first 15 seconds, made once with `ffmpeg` and cached in `~/.cache/kestrel-explorer/animated`. Only items on screen play.
- Built-in viewer: arrow keys or the scroll wheel to move between images, fullscreen (F), slideshow (S), and animated GIF/WebP. Several selected images open in the order the folder shows them.
  - **Drag an image out** of the viewer and drop a copy anywhere that takes files: the desktop, a Kestrel or GNOME Files window, a browser's upload field, a chat or mail app (apps that only take pictures get its pixels). When the whole image is in view, just drag it; when you've zoomed in (where dragging pans), hold **Alt**. It's always a copy, never a move, even into a folder on the same drive. Turned or edited and not saved, what's dragged is a copy as you see it (the file stays as it is). The app you drop it into gets the focus, as with drags from the file views.
  - **Ctrl+C** copies both the picture (for image apps) and the file (Ctrl+V in a folder pastes a copy of it).
  - **Fast:** the next and previous images are decoded ahead of time at screen size; the full image is decoded only when you zoom in past that. Until an image is ready, its preview from the thumbnail cache is shown (for RAW photos, made from the camera's embedded preview).
  - **Zoom:** Ctrl+scroll, a touchpad pinch, +/-, 0 (fit) and 1 (100%); double-click switches between fitting and 100% at the pointer. The zoom shows on screen as it changes. **K** keeps the zoom from image to image.
  - **Filmstrip (T)** of thumbnails along the bottom; click one to jump to it. **Info panel (I):** where the photo was taken first (the place a photo app wrote into it, such as city and country, its GPS position with a map link, and its altitude), then the file's details, the camera's settings, image-generation prompts (with Copy), all of its metadata, and a histogram. **Tab** hides the info line.
  - **Compare (X)** the image with the next one, side by side, or one at a time (**V**, then **B** switches between A and B), or over each other with a slider (**D**): B shows left of the divider and A right of it, starting half and half; drag the divider (or click anywhere when the images fit the window) fully left to see only A, fully right for only B. Zooming or panning one does the same to the other, so the same spot stays under the divider; images of different sizes are each fitted to the window. Two images selected: right-click → **Compare in Viewer** opens them with the slider (A: the first in the folder's order).
  - **New images in the folder join the list** while the viewer is open (when it was opened on one image of a folder), in their place in the folder's order, without changing the image shown: handy with a program that writes images as it goes. Not on tapes and floppies.
  - **Rotate (R/L) and flip (H)**, saved without losing quality: only a JPEG's or TIFF's orientation tag changes (exiftool adds one to a JPEG that has none), and a PNG or BMP is written again turned. When you leave a turned image, the viewer asks whether to save it, with **Always Save**; Ctrl+S saves at once. Preferences → Images & Videos sets ask, always or never.
  - **Crop (Shift+C)**, drag over the part to keep and press Enter, and **Resize (Shift+S)** (50%, 1920x1080, or the longer side): the viewer shows the result at once, and nothing is written yet. Crop and resize again as often as you like; Esc undoes them all. **Ctrl+S** saves the result as a new file beside the original, or over it, as you choose; leaving the image or closing the viewer asks the same (with Discard). A JPEG keeps its camera details, a PNG its generation prompts. **Straighten (Shift+O)** turns a JPEG's pixels the way its orientation tag says (jpegtran, lossless), for programs that ignore the tag.
  - **Paint and Draw (E)**: the viewer's window becomes a simple paint program, with the image at full size (and any turns or crops not saved yet). Tools: select (drag to move, Ctrl+drag to move a copy, arrow keys to nudge; cut, copy, paste, delete, crop to it), pencil, brush, airbrush, highlighter (see-through: what's under it stays readable, and crossing a stroke over itself doesn't darken it; it starts yellow and wider than the other tools), eraser, fill (with a tolerance), colour picker, text (font, size, bold, italic), line, rectangle, rounded rectangle and ellipse (outline, filled, or both; Shift for straight lines, squares and circles), each in a size you choose. The left button paints in the primary colour and the right one in the secondary colour, picked from the palette (left and right click) or any colour. The Image menu turns, flips, resizes (Ctrl+W), crops to the selection (Ctrl+Shift+X) or inverts the colours (Ctrl+Shift+I), the selection only when there is one. Ctrl+Z and Ctrl+Y undo and redo, **Reset** goes back to the image as it was opened or last saved (Undo brings the changes back), Ctrl+wheel or Ctrl++ / Ctrl+− zoom (a pixel grid shows from 800%), Ctrl+0 fits. Ctrl+S saves it as a new file beside the original or over it, as for crops; Esc or Done goes back to viewing, asking first if there are changes not saved.
  - **Quick actions:** star (*), pin (P), show in its folder (G), Open With (O), move or copy to a folder (M, C) or to one of the last nine in one key (Ctrl+1–9 moves, Alt+1–9 copies), Set as Wallpaper, Move to Trash (Delete) and undo (Ctrl+Z, which puts the image back in the viewer too).
  - It remembers its size and position, full screen, and whether the filmstrip and info panel were shown.

  ![The image viewer: a picture fitted to the window, the filmstrip of the folder's pictures below it, and the info panel with a histogram, where it was taken, the file's details and the camera's settings](screenshots/viewer.png)

- **Rotate ▸** (right-click one or more images): 90° clockwise, 180°, 90° counter-clockwise, flip horizontally or vertically, saved in the files. A JPEG's picture is turned without re-compressing it (jpegtran, from `libjpeg-turbo-progs`), its metadata kept and its orientation set to normal; one whose size isn't a whole number of JPEG blocks asks first whether to trim the odd pixels at its edge (at most 15) or only set its orientation tag. PNG, BMP, TIFF and lossless WebP are written again losslessly; HEIC, AVIF and lossy WebP ask first, since saving them again loses a little quality. Each file is written whole under a hidden name and renamed over the original; the thumbnails follow.
- **Convert Image…** (right-click one or more images): to JPEG, PNG, WebP, AVIF, HEIC or TIFF, for example iPhone photos (HEIC) to JPEG. Only the formats something installed can write are offered (Qt's image plugins; for HEIC and AVIF also `heif-enc` from `libheif-examples`); anything Qt can't read is read through ffmpeg. Options: the quality (lossy formats), the size (as it is, the longest side, or a percentage), keeping the metadata (camera, date, location; into formats other than JPEG with exiftool) or not, and the colour under transparent parts for JPEG. Photos are turned upright as their orientation says. The new files go beside the originals or into a folder you choose, never over a file, and the originals can go to the trash afterwards.

  ![Convert Image: to JPEG, the quality, the size, keeping the metadata, the colour under transparent parts, and where the new files go](screenshots/convert-image.png)

- Images and videos open in your system's default app unless you choose otherwise. In Preferences you can pick **Open images with** (system default, Kestrel's built-in viewer, or any installed image app) and **Open videos with** (system default or any installed video app). "View Image" in the right-click menu always uses the built-in viewer.
- The info panel (F3) shows EXIF details: camera, lens, exposure and GPS.
- It also shows the prompts and settings that Stable Diffusion, ComfyUI and other image generators save in PNG, WebP and JPEG files. Kestrel only reads that text from the file.

Press F1 in the app for all keyboard shortcuts.

## Converting videos and audio

With `ffmpeg` installed, right-click:

- **Convert Video…** (one or more videos): a preset first (MP4 that plays everywhere, a smaller H.265 file, WebM for the web, sound only as MP3, M4A or Opus, a GIF, or the same format just smaller), then every option in plain terms: the format, the video codec (H.264, H.265, VP9, AV1, or copied as it is: only those this ffmpeg has), the quality from "smaller file" to "better quality" or a size to aim for, the resolution, the frame rate, the sound (kept, converted or removed), speed against file size, a trim (from and to, as `1:23`), turning and mirroring, the graphics card (VAAPI or NVENC, when there is one; off by default), and extra options passed to ffmpeg as they are. Changing an option makes the preset *Custom*, and the last settings are remembered. The window shows the video's details (length, size, codecs) and a rough guess of the new size, and the exact command at the bottom. The new video goes beside the original as `name.converted.mp4` (or under a name and folder you choose), never replacing a file.
- **Extract Audio…** (one or more videos): the sound as it is (instant, no quality lost; AAC goes into `.m4a`, Opus into `.opus`, MP3 into `.mp3`, anything else into `.mka`), or converted to MP3, M4A, Opus, OGG, FLAC, WAV or ALAC with a quality in plain words. A video with several sound tracks (languages, commentary) lets you pick one, or every track (a file each).
- **Convert Audio…** (audio files, or folders): to FLAC, WAV, ALAC, MP3, M4A, Opus or OGG, for example an album in FLAC to MP3 or Opus for a phone. The quality, the sample rate and the channels (or as they are); tags (title, artist, album, track) and the cover picture are kept where the format takes them; **Even out the volume** measures each file first (ffmpeg's loudnorm, two passes) so a batch plays as loud. A folder is converted whole into a folder beside it (`Music (converted)`), with the same subfolders.

Each runs as one job with a real percentage, the time left and ✕ (several files one after another, with one summary at the end). ffmpeg writes under a hidden name that's given the real name only when finished, so a stop or a failure leaves no half-made file. The originals can go to the trash afterwards (only those converted).

![Convert Video: the video's details, a preset (MP4, plays everywhere), then the format, codec, quality, resolution, frame rate, sound, speed, trim, turn, graphics card and extra options, the new name and a size guess, and the ffmpeg command](screenshots/convert-video.png)

![Extract Audio: the sound track, keeping the sound as it is (AAC into .m4a) or converting it, where it goes, and the ffmpeg command](screenshots/extract-audio.png)

![Convert Audio for two files: the format (MP3), quality, sample rate and channels, evening out the volume, where they go, and the ffmpeg command](screenshots/convert-audio.png)

## Preferences

☰ → **Preferences…** shows every setting Kestrel keeps in one window, in tabs, including the ones you'd otherwise change somewhere in the windows (each says where else it's set, such as "Also: ☰ → View → Show Hidden Files (Ctrl+H)"):

![Preferences, Views tab: the view (grid or list), the icon sizes in the grid and the list, hidden files, the sidebar and the info panel, and the default sort, each saying where else it's set](screenshots/preferences.png)

- **General:** homepage, single-click, which apps open images and videos, opening the image viewer full screen, sharing undo between windows, developer tools.
- **Views:** grid or list, icon sizes, hidden files, the sidebar and info panel, the default sort and grouping for folders without their own, Pinned & Starred First, folder previews (how many images, which ones, the colour), and the search bar's options.
- **Sidebar:** the order of its sections and which are collapsed, and which places show (Overview, Home, Recent, Starred, the user folders, Trash; right-click one → **Hide from Sidebar** also hides it).
- **Overview:** the sections it shows and their order, the card size, the system drive, the usage bar, free space as a size or a percentage, and drive health.
- **Images & Videos:** slideshow speed, the image viewer's filmstrip, info panel, kept zoom and saving rotations, Wipe Metadata (a copy or the original; keeping the orientation and colour profile), playing GIFs and WebM videos, the preview size limit, when thumbnails and folder previews are made (and how long after you leave a folder), and the tapes and floppies you allowed previews on.
- **Files:** checksum file defaults, letting the system copy files (clones, server-side copies), keeping extended attributes and ACLs, verifying copies, whether a merge compares files by name or by contents, how the job queue runs (and starting new jobs paused, saving their logs), Find Duplicates' options, and tapes: Kestrel's copy or dd, the buffer and the drive's lowest streaming speed.
- **Archives:** the default format and each format's options for Compress…, Extract To…'s choices, whether Open as Archive opens the archive browser or the simple list, how much memory the browser may use, and forgetting saved archive passwords.
- **Windows:** opening folders from other apps as tabs, the file chooser's own view (it follows the main windows' until you set it), where a Save window starts, and its save locations.
- **Privacy:** what Kestrel remembers as you use it, each with its own switch: adding the files you open to Recent, counting the folders you open (Frequent Folders), the servers you connect to, and the image viewer's Move To / Copy To folders. It shows whether the desktop's File History switch is on (while it's off, nothing goes into Recent or Frequent Folders either way). **Clear Kestrel's History…** forgets the Frequent Folders, recent servers, the last Save folder and the viewer's recent folders in every Kestrel; **Clear Recent Files…** empties the desktop's Recent list, which other apps share. **Separate caching** keeps Kestrel's thumbnails in its own cache folder instead of the one shared with GNOME Files and other apps (see Thumbnails above).
- **Menus:** the right-click menus (below).

A change applies at once to every open window, and to the other Kestrels; a change made in a window (Ctrl+H, the zoom slider…) shows in an open Preferences window as it happens. The search box at the top filters every tab's settings. **Reset This Tab** and **Reset All** go back to the defaults, after asking.

![Preferences searched for "jobs": only the tabs with a match are enabled, with how many (Images & Videos (2), Files (5)), and the Images & Videos tab shows when thumbnails are made](screenshots/preferences-search.png)

**Your own right-click menus.** Preferences → **Menus** sets up the right-click menu separately for a folder, a file, an archive, several items, the empty space in a folder, and the image viewer. Untick an entry to hide it; drag entries (or use Move Up / Move Down) to reorder them and to move them into or out of a submenu, such as Links & Shortcuts (or the viewer's View and Rotate and Edit); add separators and submenus of your own. An entry only appears when it applies (Extract for archives, BleachBit's entries when it's installed…), wherever you put it, and entries added in later versions show up in their default place. **Reset to Default** puts a menu back as it was.

![Preferences, Menus tab, the menu for a file: a submenu "Organise" holding Move To…, Copy To…, Duplicate and New Folder with Selection…, and Pin / Unpin unticked](screenshots/menu-editor.png)

![The resulting right-click menu on a text file: Organise opens with Move To…, Copy To…, Duplicate and New Folder with Selection…, and Pin is gone](screenshots/custom-menu.png)

## Checksum files

Double-clicking a checksum file opens **Verify Checksums** instead of a text editor. It checks every file the checksum file lists, one after another, with a progress bar: each row shows ✔ OK, ✘ Doesn't match (hover for the expected and actual hash), ✘ Missing, or why the file couldn't be read, and the summary says how many passed. **Stop** stops part-way and **Verify Again** starts over. The check is one job in the Jobs window, which goes on when you close the Verify window or the Kestrel window it came from: its log has each file's result, and the files that didn't pass are listed at its end. A file that only looks like a checksum file (a `.md5` with no checksums in it) opens as usual.

![Verify Checksums for SHA256SUMS: four files, three OK and presentation.pdf Doesn't match, with the progress bar at 100% and Verify Again](screenshots/verify-checksums.png)

- Files: `.sfv`, `.md5`, `.sha1`, `.sha224`, `.sha256`, `.sha384`, `.sha512`, `.b2` (and `.md5sum`, `.sha256sum`, …), `MD5SUMS`, `SHA256SUMS`, `B2SUMS` and the like, and `CHECKSUM` files such as Fedora's.
- Formats: `md5sum`/`sha256sum` output (`hash  name`, `hash *name`, and their escaped names), BSD tags (`SHA256 (name) = hash`, as `--tag` and Fedora write them, inside a PGP-signed file too), SFV (`name CRC32`, `;` comments), and a file holding only a hash, which is for the file of the same name without the extension (`disk.iso.sha256` → `disk.iso`).
- Algorithms: CRC32, MD5, SHA1, SHA224, SHA256, SHA384, SHA512 and BLAKE2b, from the BSD tag, else from the file's name, else from the hash's length.
- Names are relative to the checksum file's folder.

In **Properties → Checksums**, **Browse…** checks one file against a checksum file: it finds the file's line (by path, else by name) and says whether it matches.

**Create Checksum File…** (right-click one or more files or folders) makes checksum files. Pick the algorithms (CRC32, MD5, SHA1, SHA256, SHA512, BLAKE2b) and whether to write one file per algorithm, as `md5sum`, `sha256sum` and the others write them (CRC32 as an `.sfv`), or one `name-CHECKSUM` file with every algorithm as BSD tags. Then pick the name and the folder to save in (by default the selection's name and folder). The files inside folders are included, with names relative to the checksum file, so `sha256sum -c` (or `cksum -c` for a CHECKSUM file) and Kestrel's own Verify Checksums can check them later. Each file is read once for all the algorithms, with progress in the status bar. A file that can't be read is left out and named afterwards. Kestrel remembers the algorithms and the layout you chose last.

![Create Checksum File for two items: the algorithms (SHA256 ticked), one file per algorithm or one with all of them, the name and the folder, and the file it creates](screenshots/create-checksums.png)

## Signatures

Double-clicking a signature (`.sig`, `.asc`, `.gpg`, `.sign`), or right-click → **Verify Signature**, checks it with `gpg` against the file it signs (the same name without the extension; a clearsigned file against itself) and says plainly what it means:

- **Valid**: the file is exactly what was signed, by whom (the key's name and key ID) and when. If you haven't verified that key (marked it as trusted in your keyring), it says so: anyone can make a key with any name, so compare its fingerprint, shown below, with the one the signer publishes.
- **Bad signature**: the file was changed after it was signed, damaged in the download, or the signature is for another file.
- **The signer's key isn't in your keyring**: its key ID and fingerprint, and **Fetch Key…**, which asks first and then gets it from keyserver.ubuntu.com and checks again.
- Also: a key that has expired or been revoked, and a signature whose file isn't there.

**Show gpg's Output** shows gpg's own words. A key opens as usual, an encrypted `.gpg` or `.asc` file as Decrypt (below). A signed checksum file (`SHA256SUMS` with `SHA256SUMS.gpg`, `.asc` or `.sig` beside it) is checked first, then every file it lists (Verify Checksums): opening either the checksum file or its signature does both. Needs `gnupg` (usually installed).

![Verify Signature: Valid signature: the file is exactly what the key's owner signed, and when, with the signature and signed file, the key ID and the fingerprint; Check Again and Show gpg's Output](screenshots/signature.png)

## Encrypting and decrypting

Right-click one or more files → **Encrypt…** makes an encrypted copy beside each with `gpg` (OpenPGP): `name.gpg`, or `name.asc` with **As text**, to paste into an email. The originals stay as they are. Two ways:

- **With a password** (typed twice): anyone who has it can open the file. AES-256, as Compress… encrypts tar archives; the password goes to gpg privately (not on its command line) and gpg's agent doesn't keep it.
- **To people's keys**: tick the public keys in your keyring of the people it's for; only they can open it, and there's no password to pass on. Each key says whether you've verified it's really theirs (anyone can make a key with any name: compare its fingerprint, shown when you hover over it, with the one they gave you). **Also to my own key** (on when you have one) lets you open it too.

![Encrypt Tax return.pdf: with a password (typed twice) or to people's keys, listing the keys in the keyring and whether each is verified, Also to my own key, and As text (.asc)](screenshots/encrypt.png)

Double-clicking an encrypted `.gpg`, `.pgp` or `.asc` file, or right-click → **Decrypt**, makes a decrypted copy beside it, under its name without the extension (or the next free name). gpg looks at it first: one encrypted with a password asks for it (a password saved in your keyring for that file is tried first, and **Remember this password** saves it there), one encrypted to your key lets gpg ask for your key's passphrase in its own window, and one encrypted only to other people's keys says so, with their key IDs. If what was inside was also signed, it says whether the signature is good and by whom.

Either way it's a job, and the new file appears only once gpg has finished: a wrong password, a cancel or a failure leaves nothing behind, and no file is ever replaced. Needs `gnupg` (usually installed). An encrypted tar archive (`name.tar.zst.gpg`, from Compress…) still opens as an archive.

## Finding duplicate files

Right-click a folder, several folders or a drive (in the sidebar or on the Overview) → **Find Duplicates…** finds the files with the same contents there. It's quick: only files of the same size are read, first their beginnings, then (where those match too) the whole file, so files in a group are identical. It runs as a job with progress and **Stop**, waiting for its turn on the drive. Options (kept for next time, also in Preferences → Files): the smallest size, look in subfolders, include hidden files, skip hard links (they're one file, not copies). It stays on each folder's own drive.

The results list each group with its files' thumbnails, folders, dates and sizes, and the space that can be freed. A **Keep** box on each file, and helpers to keep **the oldest**, **the newest** or **those in a folder** in every group. Then **Move the Others to Trash** (Undo brings them back) or **Replace the Others with Hard Links…** (on the same drive only, asking first: each becomes the same file as the one kept, so the space is used once). A group with no file kept is never touched, and a file that changed since the search is left alone. Double-click a file to show it in its folder.

![Find Duplicates in Pictures: two groups of identical files, each file with its thumbnail, folder, date and size and a Keep box, the space that can be freed, and the buttons to keep the oldest, the newest or those in a folder](screenshots/find-duplicates.png)

## What's using this space? (Disk Usage)

Right-click a folder → **Disk Usage…**, or a drive in the sidebar or on the Overview (its card also has a button beside the usage bar, **What's using this space?**). A window shows what fills it as a treemap: each subfolder a block sized by what it holds, with its biggest subfolders and files inside it, a few levels deep, each top block in its own colour. A list beside the map has the folder shown, biggest first, with each item's size and share.

- **Click a folder** (in the map, or double-click it in the list) to go into it; **Back** (or Backspace, Alt+Left, the mouse's back button, or a folder named in the path above the map) goes up. **Hover** over a block for its size, its file count and its share of the folder shown and of everything counted.
- A folder's smaller files are drawn together as one hatched block ("40 smaller files"); a folder under 128 KB is one block, not gone into.
- **Right-click** a block or a row: **Open**, **Show in Folder**, **Move to Trash** (taken off the map; Undo as usual) and **Properties**. Double-click a file to open it.
- Counting is a job, with progress, **Pause** and **Stop**, waiting for its turn on the drive like a copy; it stays on the folder's own drive (a drive mounted inside it isn't counted). Sizes are counted as Properties counts them (each file's size, a hard link under each of its names).
- The folder sizes Properties remembers show at once, with when they were counted, while it counts again; what it counts is remembered for Properties in turn. **Recalculate** counts again.
- On a tape or a floppy it doesn't count until you click **Count Now**: counting reads every folder there.

![Disk Usage for a home folder: a treemap with a block for each folder and its biggest files inside it, and beside it the folder's items, biggest first, with their sizes and shares](screenshots/disk-usage.png)

## Drive images: backing up and mounting

**Back Up Drive to Image…** (right-click a drive in the sidebar, or its card on the Overview, mounted or not) copies
the drive byte for byte into an image file: that partition, or its whole disk. Tick **Compress** (zstd: the drive's
empty space takes almost nothing) and **Encrypt with a password** (gpg, AES-256, as Compress… encrypts tar archives),
and the image is never on the disk unencrypted. Reading the drive asks for the administrator password once (the admin
helper only reads it; compressing, encrypting and writing are done as you). It runs as a job with progress and speed,
writes under a hidden name and is renamed into place only once the whole drive has been read: a cancel or a failure
leaves nothing behind. It won't save onto the drive being read, checks the free space first (a compressed image's
size can't be known, so it asks), and asks first while the drive is mounted for writing (unmounting it gives the most
faithful copy).

![Back Up Drive to Image: the device to copy and its size, the folder and name of the image, Compress (zstd) and Encrypt with a password, and how much the drive holds and how much is free there](screenshots/backup-image.png)

**Mount Image** (double-click an `.img`, or right-click any `.img`, `.iso` or `.raw`) sets the image up as a drive
through udisks, as GNOME's Disk Image Mounter does, and mounts its file systems read-only (**Mount Image for Writing**
for a plain image you can change). They show in the sidebar and on the Overview like a plugged-in drive; unmount the
last of them and the image is detached. A LUKS-encrypted file system inside asks for its password (it can be
remembered in your keyring, like archive passwords). A compressed (`.img.zst`, `.xz`, `.gz`) or encrypted (`.img.gpg`,
as Back Up makes them) image is expanded first into a copy in your cache folder, after asking (the copy isn't
encrypted while it's there), mounted read-only, and deleted once unmounted. An `.iso` still opens as an archive when
double-clicked.

## RAM disks and private mode

A **RAM disk** is a folder whose files are kept in memory: very fast, and gone when it's taken down. ☰ → **New RAM
Disk…** (or right-click one in the sidebar's **RAM Disks**) makes one:

- **Without a size limit** (no password): a folder in `/dev/shm`, in Kestrel's own folder there that only you can open.
  It shares the memory set aside for `/dev/shm` (half the RAM). The desktop empties it when you log out.
- **With a size limit of its own**: a tmpfs mounted on a folder you choose (new or empty), with the size you set. It
  uses memory only for what's in it. Mounting it, and changing or removing it, asks for your password once (the
  [admin session](admin.md)).

How long it lasts:

- **Until Kestrel closes**: taken down when the last Kestrel closes, also after a crash. (One with a size limit is
  emptied then; the empty mount, using no memory, goes when the computer restarts or it's removed.)
- **Until you log out or restart** (without a size limit) / **until you restart** (with one).
- **Always: back, empty, at every login** (or every start, with a size limit).
- **Always, with its files saved to disk**: pick a folder on disk. Its files are loaded from there when the RAM disk
  comes up, and saved there when you log out or shut down, every so many minutes in between (15 by default; 0: only
  at logout and shutdown), and with right-click → **Save to Disk Now**. Each save copies only what changed, writes
  each file under a hidden name and renames it into place, so a cut-off save leaves every saved file whole, old or new;
  what was deleted in the RAM disk is deleted from the saved copy after. One that came up without its files (a load that
  failed) is never saved over the saved copy. A power cut loses what changed since the last save. The loading and
  saving are done by systemd user units (`~/.config/systemd/user/kestrel-ramdisk-*`), so they also happen while Kestrel
  isn't running; they're removed with the RAM disk.

RAM disks are listed in the sidebar's **RAM Disks**, greyed while one isn't in memory (a click brings it back).
Right-click one to edit, save or remove it.

![New RAM Disk: its name, a size limit of its own (with a size and where it's mounted) or none, how long it lasts, and the folder its files are saved to](screenshots/ramdisk.png)

**Private mode** (☰ → **Private Mode**, or Preferences → Privacy): Kestrel's caches (the thumbnails and folder previews
it makes, folder sizes, job logs) and its histories (Frequent Folders, recent servers, remembered syncs, the image
viewer's Move To / Copy To folders, the last Save folder) are kept in a hidden RAM disk of its own, and nothing is added
to the desktop's Recent. Thumbnails made before are still shown, read from the usual cache (only Kestrel's own while separate caching is on). Every Save window (Kestrel's
own and other apps') starts in the **Private** folder, in memory too: to save to disk, choose another folder. The status
bar, the window title and the sidebar say private mode is on. It stays on, also after Kestrel is closed and opened
again, until you turn it off. Closing the last Kestrel deletes all of it, also the files saved in Private, and so does
leaving private mode. Before that, it says which files will be deleted, until you tick **Don't show this again**
(Preferences → Privacy turns it back on). Settings, stars, bookmarks and folder colours are still saved as usual.

## Comparing and syncing folders

Right-click a folder → **Compare With…** asks for another folder and lists the differences, through every subfolder: only on one side (a folder there is one row), newer on one side, or the same name with other contents. By size and date, or tick **Compare contents** to read the files byte by byte. Choose what's listed (the same items are hidden), and for the items selected: **Open Left** / **Open Right**, **Copy to Right →** / **← Copy to Left** (asking before replacing anything), **Trash on Left** / **Trash on Right**. The list is compared again after a copy.

![Compare Folders: Documents and its copy on the Backup drive, the kinds of difference to show, and the 7 differences, each with what differs and both sides' sizes and dates; buttons to open, copy or trash either side](screenshots/compare.png)

Right-click a folder → **Sync To…** (or ☰ → **Sync Folders…**) makes a destination match a source, one way, such as Pictures → a backup drive. **Preview** lists exactly what will be copied, replaced (also where the destination's copy is newer, said as such) and, if you tick it, deleted from the destination; **Sync Now** runs it, as a job. With `rsync` installed it does the copying (it resumes an interrupted copy and only sends what changed); otherwise, or if you choose, Kestrel's own copy does. Either way a file being replaced is kept until its new copy is complete. Deleting on the destination is off by default, and asks again before deleting anything (for good, not to the trash). **Save Pair…** keeps the folders and choices under a name ("Pictures → Backup HDD"); pick it under **Saved** and **Run** previews and syncs it in one click. A pair on a removable drive is found by its file system's UUID wherever the drive is mounted next time. Every sync that runs is also remembered on its own, without a name (the last five for each folder): **Sync To…** on a folder synced before, from either end, opens already filled in as its latest sync was run (the same From and To, the right way round, deleting or not, rsync or Kestrel's copy), so only **Preview** and **Sync Now** are left; its other past syncs are under **Last synced**. A remembered folder that isn't there now (deleted, or on a drive that isn't connected) is said, not just filled in.

![Sync Folders: from Pictures to the Backup drive's Pictures, deleting or not, rsync or Kestrel's own copy, and the preview: what will be copied and replaced (where the destination's copy is newer, said as such), with sizes](screenshots/sync.png)
