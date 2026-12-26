# Tests

← Back to [the README](../README.md) · [Development](../docs/development.md) · [Test changelog](CHANGELOG.md)

Automated tests for Kestrel Explorer. What changed in them for each version, and why: [CHANGELOG.md](CHANGELOG.md).

```bash
tests/run.sh                     # build, then run every test
tests/run.sh fileops atc_undo    # only some of them
```

`run.sh` builds the app (`build/kes`, in Release mode like `install.sh`) and the test programs (`build/tests/`) in one build, through ccache when it's installed. It then runs each test and prints its `PASS` / `FAIL` / `SKIP` lines, how long it took, and a summary. It exits with 0 only if every test passed. A full run takes about 4 minutes after the first build. A test still running after 10 minutes is stopped and counts as failed (the installer test after 30: it runs `install.sh`, which builds the app again in the same build folder, all of it when the compiler cache is empty).

To build into other folders, set `KESTREL_BUILD_DIR` (for example `KESTREL_BUILD_DIR=build-mint tests/run.sh` builds into `build-mint/`, the tests in `build-mint/tests/`). That keeps two machines' builds apart when they share this folder, such as a virtual machine with an older Qt.

## Your own setup is never touched

Each test runs:

- with a **throwaway home folder** (`mktemp -d`, deleted afterwards), so your files, settings, bookmarks, trash, thumbnails and `mimeapps.list` are left alone;
- on a **private D-Bus session bus** (`dbus-run-session`), so your running Kestrel windows, GNOME Files and the real tower never see the test;
- **offscreen** (`QT_QPA_PLATFORM=offscreen`), so no windows appear.

The installer test also uses a keyfile GSettings backend, so your real dock isn't changed. It replaces `pgrep` and `sudo` with stubs, so it can't close a running GNOME Files or install packages.

## Fast or slow, the same result

A check tests the code, not the machine: it passes on a fast desktop and on a slow runner (the sanitizers, 2 CPUs, a
busy machine) alike, and fails on either when the code is wrong.

- **Wait for what you check**, never a fixed time: `wait_for` (it never gives up before 30 s, so a slow runner only
  makes a passing check take longer), `finished_task()` for a job's record, `FakeFlight::join()` before anything this
  Kestrel reports to the tower.
- **"Nothing happened"** needs a point after which it would have: `FakeFlight::sync()` (everything the tower passed
  on before it has been heard), the job having ended, a later message.
- **No time limits**: not "took under 500 ms", not "held the window under 1 s". Count what the code did instead: the
  UI thread's waits on a busy drive (`util::test_ui_waits`), the status line's updates (`stats::counted`). A rate is
  measured against the time that actually passed.
- **Part-way is held, not raced**: not "a file big enough that the cancel comes first". Hold the work where the check
  needs it: `KESTREL_TEST_COPY_HOLD_AT` (Kestrel's copy pauses itself), `KESTREL_TEST_COPY_HOLD` (the admin helper's
  copy waits), a `Task::progress` handler on the job's own thread, a FIFO written when the test says, a job holding
  a drive.

`tests/ci-local.sh --cpus 2 --repeat 3` runs the suite slower, several times: what passes here once and fails there
is a check that times the machine.

## What's tested

| Test | Checks | Covers |
|---|---|---|
| [`fileops`](#fileops) | 200 | File operations |
| [`archives`](#archives) | 88 | Archives through the window, the archive browser and its RAM cache, remembered passwords |
| [`prefs`](#prefs) | 37 | Preferences and the right-click menus' layouts |
| [`atc_sync`](#atc_sync) | 23 | The tower |
| [`atc_tasks`](#atc_tasks) | 35 | The shared task list |
| [`atc_undo`](#atc_undo) | 22 | Undo between Kestrels |
| [`atc_tabs`](#atc_tabs) | 20 | Open folders as tabs |
| [`devices`](#devices) | 22 | Phones and cameras |
| [`sidebar`](#sidebar) | 32 | Rearranging the sidebar, and its Mounts section |
| [`pinned`](#pinned) | 31 | Pinned items and folder sorts |
| [`groups`](#groups) | 50 | Grouping by date |
| [`slow`](#slow) | 52 | Tapes and floppy disks (slow drives) |
| [`jobs`](#jobs) | 66 | The job queue, the Jobs window and the Tower window |
| [`theme`](#theme) | 86 | Following the desktop's theme and settings; folder previews and thumbnails |
| [`chooser`](#chooser) | 49 | Kestrel as the system's file chooser |
| [`admin_helper`](#admin_helper) | 62 | The admin helper, the part that runs as root |
| [`ui`](#ui) | 42 | Menus, shortcuts, accessibility, drag and drop |
| [`parsing`](#parsing) | 5 | Parsing modelled on Python's |
| [`search`](#search) | 29 | Searching: filters, and inside files |
| [`viewer`](#viewer) | 114 | The image viewer, its paint mode, and saving its changes |
| [`tools`](#tools) | 102 | Find Duplicates, Disk Usage, Compare, Sync, Verify Signature, Encrypt / Decrypt, disk images, RAM disks and private mode |
| [`overview`](#overview) | 53 | The Overview, Starred, Frequent Folders, drive health |
| [`media`](#media) | 50 | Rotating image files and converting media |
| [`i18n`](#i18n) | 8 | Translations |
| [`installer`](#installer) | 73 | `install.sh` and `kes-setup` |

The counts are those of CI's Ubuntu 24.04 job for 0.3.5-beta.4, skipped checks included. A machine with more tools
(rar, zpaq, ripgrep…) runs a few more, where a single `SKIP` there stands for several checks.

### fileops

**File operations.**

- **Copy:** contents, permissions, modification time, relative and broken links, empty folders, names with `%`, `%1` and non-ASCII letters.
- **Move:** a rename on the same drive. Replace.
- **Merge:** replaces nothing by default: a file whose name is taken is put beside it as `name-(1).ext` (`-(2)` when that's taken too, before `.tar.gz`, and after an earlier `-(n)` is taken off), folders of the same name are merged into, a file meeting a folder goes beside it; with "Replace files with the same names" ticked they're replaced. Resuming one (the admin session finishing a copy) leaves the copy made before and adds no second copy. A merge that fails part-way (a write error) keeps every file that was there and adds only whole files.
- **Merge by contents** (SHA-256): files and links identical to the ones there aren't copied (also in a folder merged into); a different one goes beside as `name-(hash).ext`, found identical when merged again, and as `-(1)` when other contents hold the hashed name; a move puts the identical originals in the trash and leaves no source folder; Keep Both by contents for a single identical file adds nothing. The conflict window's box for it starts as Preferences says and excludes the box to replace.
- **Names that aren't valid UTF-8:** a folder with such a name opens and lists what's in it byte for byte.
- **Merge into a folder that contains the source** (`x/1/1` moved to `x`, merged into `x/1`) with the source holding a folder named like itself (`x/1/1/1`): the copy stops with an error when it reaches the source itself, nothing lost (the lost-file report); pasting such a folder is refused with a message, no conflict dialog.
- **Delete:** read-only folders and links to folders.
- **Cancel:** a copy cancelled part-way leaves no half-copied files.
- **Without RENAME_NOREPLACE or hard links** (as on an LTFS tape; `KESTREL_TEST_NO_LINK`): a copy to a new name works, a file appearing under the name meanwhile is kept, and `put_new` refuses a taken name.
- **A folder copied to a new name** has that name from the start and fills in file by file. Cancelled or failing part-way, it keeps the files finished so far, whole, with the original's permissions; Ctrl+Z puts it in the trash.
- **How a file is copied** (Preferences → Files → Copying), each way whole and logged, and each failing part-way keeping the file it would have replaced, with no part file:
  - setting off: Kestrel's own loop (a file size limit part-way);
  - on, no clone (`KESTREL_TEST_NO_CLONE`): copy_file_range (a file size limit, a read error after its first 4 MB piece via `KESTREL_TEST_COPY_FAIL_AT`, a cancel between pieces);
  - a clone, where the test's drive can make one (Btrfs, XFS, ZFS 2.2+), with an error once it's in; skipped elsewhere (ext4 and overlayfs can't).
- **Extended attributes and ACLs** (Preferences → Files → Copying, off by default): none copied while off; on, a file's and a folder's `user.*` attributes arrive, and an ACL (where setfacl and the file system allow); a destination that can't hold them (`KESTREL_TEST_XATTRS_UNSUPPORTED`) still gets the copy, and the log names what was left out once for the job. Skipped on a file system without `user.*` attributes.
- **Verify copies** (off by default): on, a copy is read back and matches, hashed while Kestrel copied it or read again where the system copied it; one that reads back different (`KESTREL_TEST_CORRUPT_COPY`) is named in the log and the job's failures and kept.
- **Replacing a file** keeps the old one until the new one is complete:
  - cancelling part-way, or a write that fails part-way, leaves it as it was and no temporary file;
  - a symlink in the way is replaced rather than written through;
  - another hard link of the old file is left alone.
- **Replacing a folder** does the same: a cancel or a write that fails part-way keeps the old folder and leaves no half-made copy. Copying or moving a folder onto another replaces it whole.
- **A destination another program saves meanwhile** (free when the job was planned, then saved while a file or folder copy runs, or before it starts) is kept and the conflict reported; only Replace replaces. Also when decompressing a single file.
- **The Link window:** a free window whose two browsers are inside it; the picks previewed in the folder with nothing made; a preview renamed in place and the kind kept by Add to List; a name taken shows in the list and OK makes nothing; OK's summary, then the link made (no part names left) and Undo offered. Edit Link… renames and repoints a link in one step, and Undo puts it back. A link changed by another program meanwhile, or a name taken, is never overwritten; a link whose replacement can't be made keeps what it held; a file's other names (hard links) are found.
- **Trash and undo:**
  - Move to Trash, and where the item came from;
  - undo of trash, move, copy (into the trash, not deleted) and rename; undo explaining what it can't put back;
  - a copy that replaced a file isn't undone (only the other copies of a batch are);
  - Move to Trash on a selection that holds something already in the trash trashes the rest and asks only about that one.
- **Rename:** a batch rename that fails part-way puts every item back (a dangling symlink too) and replaces nothing.
- **Conflict dialog:** says a merge replaces nothing; its box to replace starts unticked; Enter means Merge (folder) or Keep Both (file); a file's Replace can't be clicked until the box is ticked. Planned through it, Merge without the box replaces nothing (and "for all" keeps both for a file), with it replaces.
- **Unique names:** `a (copy).txt`, `a (copy 2).txt`, `a (2).txt`.
- **Links:** symbolic, relative and hard links.
- **Desktop shortcuts:**
  - to items whose names hold quotes, `$`, backquotes, backslashes, `%` and line breaks that try to add keys of their own: the name and path stay whole and no keys are added (read back with GLib's own parser);
  - they pass `desktop-file-validate` (skipped where it isn't installed);
  - opening a program's shortcut runs that program alone, with no arguments;
  - a name holding other control characters is refused.
- **Other apps' locations:** `trash:///` and `recent:///`.
- **Folder sizes.**
- **Opening archives:** double-clicking one opens the Extract dialog (but not a `.deb`, `.iso` or `.apk`).
- **Checksum files:**
  - recognised by name (`.sfv`, `.md5`, `.sha256`, `SHA256SUMS`, `…-CHECKSUM`);
  - read in every format: `md5sum`'s with escaped names, BSD tags in a PGP-signed `CHECKSUM`, SFV with comments and Windows line ends, a lone hash for `x.sha256`;
  - checked with each algorithm (matching, changed and missing files);
  - double-clicking one opens Verify Checksums, which checks every file it lists;
  - Properties' Checksums tab checks a file against a chosen checksum file.
- **Create Checksum File:**
  - one file per algorithm (`md5sum`'s format, SFV for CRC32), or one with every algorithm as BSD tags; they verify as OK;
  - includes the files inside folders, escapes names, and leaves out its own older copy;
  - leaves out (and names) a file that can't be read;
  - its dialog starts from the item's name and folder.
- **External programs:**
  - a program's timeout holds even without pipes or after it closes its output (the program is stopped);
  - a tool still running when nothing refers to it any more is stopped;
  - writing to a program that exits without reading its input doesn't kill Kestrel (with SIGPIPE at its default).
- **Symlinks inside a tree are never followed:** a merge copy doesn't write through one in the destination, copying onto one replaces the link, and a folder swapped for a symlink during a delete doesn't let it delete outside the tree.
- **Crafted archives** (tar.gz, zip, 7z and rar in `tests/fixtures`: `../` names, absolute paths, a symlink out of the destination and a file through it) can't write outside the folder they're extracted into, and leave no symlink that leads out of it (skipped where no tool for one is installed). Extracting into an existing folder keeps the user's own links there.
- **Folders-only walk** (like `tree -d`, for folder preview builds): reaches every folder a full walk does and lists no files.
- **Damaged archives** (rar, 7z and zip made by the test, one file failing its checksum): with "Keep damaged files" they extract, listing that file and keeping the good one whole; without it they fail with a message naming the option (unrar leaves no damaged file). Skipped where rar and unrar, or 7z, aren't installed.
- **Decompressing a single file** (`note.txt.gz`) where the destination already has a symlink of that name never writes through it, whether the link dangles (which would create its target) or points to a file (which would be truncated), with Keep both and with Replace. A failed decompress leaves the file it would have replaced and no temporary file.
- **A full disk** (a file-size limit standing in for one):
  - compressing over an archive that fails part-way keeps the old archive and no half-made one (one that succeeds replaces it);
  - Kestrel's own files (written in one step) keep their old contents and their permissions, and a symlink stays a symlink;
  - a new file never replaces one that's there, and one that fails part-way leaves nothing;
  - a move between drives keeps the original and no half-made copy (skipped where there's no second filesystem).
- **`KESTREL_STATS`:** folder listings, copy speed, archive jobs and tasks at once are counted.
- **Password-protected archives:** rar, zip and tar.gz (through gpg) are made and opened, a wrong password is refused, and a watcher on every process's command line never sees the password (skipped where rar, unrar, 7z or gpg isn't installed).
- **BleachBit** (a stand-in `bleachbit` that only touches the test's home):
  - Shred runs `bleachbit --shred` on the chosen files and folders and reports what's still there afterwards;
  - Empty Trash with BleachBit hands it every item in the trash and its record;
  - ✕ stops it.
- **Properties remembers a folder's size:**
  - counted once, then shown at once with how old it is, also when the folder changed since;
  - Recalculate is a queued job; a stopped one stores nothing, a finished one replaces it;
  - a copy into the folder drops it and its parents';
  - another folder later under the same name isn't given it.
- **New Folder with Selection:**
  - a free name window offering a free name;
  - the items moved into the new folder beside them; Undo puts them back and removes it;
  - a taken name isn't replaced (asked again);
  - a move failing part-way keeps what moved in the folder and the rest where it was.
- **Wipe Metadata…** in the right-click menu (skipped without exiftool):
  - shown for images, not other files;
  - as a copy (the default) it writes `name (no metadata).png` without the metadata and leaves the original and non-images alone; Undo trashes the copy;
  - wiping the original asks first, and closing the question changes nothing.

### archives

**Archives through the window: Extract All, Open as Archive (the archive browser and its RAM cache, the simple list), Test, and remembered passwords.**

- **Checksum files made while a tar archive is compressed:**
  - a tar.gz's `.sha256` and `.sfv` and a plain tar's `-CHECKSUM` hold the finished archive's hashes (as sha256sum, md5sum and sha512sum say, and as Verify Checksums checks them), also through gpg;
  - the command shown names them;
  - a full disk part-way says so and keeps the old archive and checksum file, and ✕ leaves nothing;
  - Compress… offers it for tar formats only.
- **Tar archives with a password** (through gpg; skipped where it isn't installed):
  - a tar and a tar.gz made with one open in gpg itself with that password only, and show no file names;
  - the command shown pipes through gpg without the password;
  - a `.tar.gz.gpg` is an encrypted tar (a `.txt.gpg` isn't an archive);
  - the quick password test, listing (only with the password), extracting and testing;
  - a wrong password is reported as one and extracts nothing;
  - one failing part-way (file-size limit) keeps the old archive and no part;
  - Compress… offers the password and names it `.tar.gz.gpg`;
  - Open as Archive and Extract Here ask for its password.
- **Listing and extracting** 7z, zip, tar.gz, rar and zpaq archives (rar and zpaq skipped where not installed):
  - a single file or a folder from each; a taken name gets a number, nothing replaced or left over;
  - big ones (25,000 files, a listing of several MB) are listed in full, and the quick password test refuses a wrong password on a big encrypted 7z;
  - a failed partial extraction (file-size limit) leaves nothing;
  - a folder taken out on its own leaves out a symlink that would then lead outside.
- **Test:**
  - tells sound archives from damaged ones (naming the file) and a wrong password apart;
  - the menu's Open as Archive / Test Archive(s);
  - Test Archives asks for passwords and tells the results in one message.
- **The archive window** (the simple list): asks for the password of encrypted names, is a free window, opens once, extracts the selected files; with encrypted files, asks once when one is extracted.
- **Which archives a selection holds** (a split set once, by its first part; no other files) and the menu it gets:
  - Extract All Here / Extract All To… for several;
  - Extract Here / Extract To… for a split set selected whole;
  - no Extract with other files mixed in;
  - a split set of a format whose tool is missing gets "Extract (install …)".
- **The quick password test** tells the right password from a wrong one for 7z (also with encrypted names), zip, rar (also with encrypted names) and zpaq (skipped where rar/unrar or zpaq isn't installed).
- **Extract All:**
  - asks once for the first encrypted archive, again only for one that password doesn't open and after a wrong one;
  - each archive goes into its own folder;
  - one summary at the end names what was extracted and what failed (a damaged archive, which leaves no folder);
  - the password window a job asks with is a free window; cancelling one archive's password window skips just that archive;
  - ✕ while the job waits for a password closes the window and stops the job, with a summary of what was done;
  - Extract Here on one archive asks (again when wrong) without a summary window.
- **No keyring:** with the Secret Service's name held by the test (so the bus can't start a keyring), Kestrel sees no keyring and the password window has no Remember box.
- **Remembered passwords**, with a real `gnome-keyring-daemon` on the test's private bus (its sockets in the test's own runtime folder; skipped where it isn't installed):
  - an archive's fingerprint follows its contents, not its name;
  - nothing is saved unless Remember is ticked;
  - a ticked password is saved for that archive, found again after it's renamed and moved;
  - other archives are tried with the saved passwords before asking;
  - Preferences → Forget Saved Archive Passwords deletes them.
- **Compress…'s volume sizes:** offered by what they fit, a DVD's exact size passed in bytes, Custom… with a size in KB making volumes of exactly that size, the choice remembered per format.
- **Opening and dragging out of the archive window:**
  - a file opens with its app (a read-only temporary copy, through a test application);
  - items dragged onto a Kestrel folder are extracted straight into it (no temporary copy); for another app when its drop asks (into the temporary folder);
  - encrypted ones whose password isn't known are offered to Kestrel only;
  - day-old temporary copies are deleted.
- **The archive browser** (Open as Archive's default window), on a 7z of pictures, a text file and folders:
  - it's a free window, opening inside the archive's one top folder, folders first then by name (also sorted descending);
  - into a folder, back, forward and up (the folder left selected), up to the archive's top;
  - the list and the panes' grid (GridDelegate), each zoomed on its own;
  - the pictures' thumbnails are made from copies in the RAM cache (`KESTREL_SHM_DIR`, outside the home folder), and nothing lands on disk: no thumbnail, folder preview or file named as a member;
  - Copy puts the member's cached copy on the clipboard (pinned while it's there), and Paste in a Kestrel window copies it;
  - a drag hands over cached copies, copy-only and pinned until the drag ends; dropped on a Kestrel folder they're copied, the cached copy kept;
  - Space shows the picture in the image viewer from its cached copy, pinned while shown;
  - encrypted files under readable names get no thumbnails until the password is given (opening a file, or Extract), then they do;
  - closing the window deletes its copies.
- **The RAM cache** (`archivecache`):
  - full, it deletes its oldest copy first, passing over one that's pinned and one a program has open;
  - with every copy in use it says it's full and deletes nothing; a member bigger than the whole cache is refused;
  - an extraction held once whole in its part folder (`KESTREL_TEST_CACHE_HOLD`) shows nothing under the member's name, and cancelled leaves nothing (no part folder, no room kept); not cancelled, the copy is renamed into a folder of its own under its name;
  - at start-up a cache folder whose Kestrel has gone (its lock free) is deleted, the running one's kept.
- **Preferences → Open as Archive opens: the simple list** opens the plain member list instead.
- **Without 7-Zip** (`KESTREL_TEST_HIDE_TOOLS=7z`): unzip lists a zip, extracts single items whose names hold `[ ] * ?` (as names, not patterns) and tests it (skipped where unzip isn't installed).

### prefs

**Preferences and the right-click menus' layouts.**

- **The tape buffer's size** now, and when the system can't spare the largest size.
- **Every setting the code reads is in Preferences' list** (a scan of `src/`, so a new one can't be left out).
- **The window:**
  - a free window with its tabs (an & in a tab's name shown as one) and a control for every setting;
  - a change applies at once to every open window (hidden files, list view, icon size, Pinned & Starred First, the default sort, the sidebar, folder previews) and is told to the other Kestrels with its key;
  - a change made in a window shows in it;
  - the search box; a homepage that isn't a folder refused;
  - the file chooser's own view;
  - Sidebar → Places shown: an unticked place leaves every window's sidebar, and Hide from Sidebar shows unticked;
  - Privacy: Recent, Frequent Folders and recent servers aren't recorded while their switch is off; the desktop's File
    History is shown; Clear Kestrel's History and Clear Recent Files ask, then clear;
  - a format's options and Extract To…'s choices used by those windows;
  - Reset This Tab and Reset All.
- **The menus:**
  - every entry has an id, and the default layouts list them in the menu's order;
  - a saved layout hides, reorders, moves entries out of and into submenus without stray separators;
  - entries that don't apply don't appear;
  - an & in a submenu's name (Links & Shortcuts, one of the user's own) shows as one;
  - a layout is per kind; entries added later appear in their default place;
  - the editor's changes, also told to the other Kestrels.

### atc_sync

**The tower.**

- The first Kestrel starts it and checks in.
- Stars, folder colours, covers, bookmarks, saved Preferences and cleared caches are reported to other Kestrels, and changes from other Kestrels are picked up (including bookmarks appearing in the sidebar).
- Saving keeps another Kestrel's change.
- A crashed tower is replaced and everyone checks in again.
- **The protocol:**
  - malformed, unknown, oversized and wrongly typed messages (and a flight's own "left") aren't passed on;
  - unknown fields are allowed; only valid undo entries are kept;
  - a flight speaking another protocol version (or naming none, so speaking the old 1) is ignored.
- With `KESTREL_STATS`, a report's time to arrive through the tower is counted.

### atc_tasks

**The shared task list.**

- **Status bar:** another Kestrel's running job shows in a new window's status bar (🛡 for admin jobs); ✕ asks the owning Kestrel to cancel it.
- **Reporting:**
  - jobs here are reported, throttled to about two progress reports a second;
  - a second window sees the first window's job;
  - a cancel from another Kestrel stops a job here;
  - a Kestrel that leaves takes its jobs with it;
  - a restarted tower gets the running jobs again.
- **The one Jobs window:**
  - opening it tells the other Kestrels, and one opened in another Kestrel closes ours;
  - it lists another Kestrel's running job (with how long it has taken) and finished one;
  - choosing one asks that Kestrel for its steps and log and shows them, where it is in its steps too, also a finished one's;
  - Pause on one outside the queue asks it to pause it;
  - another Kestrel's thumbnail jobs are listed, and Stop on one asks it to stop it.
- **Ours, for a Jobs window elsewhere:**
  - our finished jobs are told;
  - asked for a job's steps and log, we answer the Kestrel that asked;
  - another Kestrel's Pause and Resume pause and resume our job outside the queue.
- Finished jobs stay until Clear Finished: another Kestrel's newer list adds to its older one, a closed Kestrel's stay
  (saying their log is gone), and more than 50 of ours stay.
- **Clear Finished** forgets every Kestrel's finished jobs, and another Kestrel's clears ours.

### atc_undo

**Undo between Kestrels.**

- Off (the default): each Kestrel undoes only its own actions.
- On: Ctrl+Z undoes the newest action from any Kestrel, each action is handed out once, and trash and create entries are sent as `[path, ""]`.
- The Link window's batches (kind `links`): a changed link's old contents are accepted for that kind only, and Ctrl+Z puts another Kestrel's changed link back.
- With no tower, undo falls back to the Kestrel's own history.

### atc_tabs

**Open folders as tabs.** Real `kes` programs (this project's `build/kes`) are launched against an open window.

- Off: they keep their own windows (still running after a while: one that crashes doesn't count).
- On: they hand their folder over and exit, and it becomes the current tab; a second one adds another tab.
- Exceptions: a Kestrel started from an activated conda environment, or without a folder, keeps its own window.
- A handoff carrying a selection opens with the item selected, and "Show in folder" opens a tab with the item selected.

### devices

**Phones and cameras.** No real device is needed: nothing reaches a gvfs mount.

- **Recognised paths:** an iPhone (afc), a camera or an iPhone's photos (gphoto2) and an Android phone (mtp); network shares and local folders aren't.
- **Videos:** from gphoto2, which sends the whole file on every open, they're copied before they play; the others play in place.
- **In the Overview:**
  - the duplicate (shadowed) mounts gvfs lists are skipped;
  - phones go under Phones & Cameras rather than Network;
  - the hints say what to do on the device (tap Trust, choose File transfer, PTP mode).
- **On a phone:** folders get no preview mosaic, photos are queued for a thumbnail, and one that can't be read fails without hanging. Local photos still get thumbnails.

### sidebar

**Rearranging the sidebar, and its Mounts section.**

- **Rearranging:**
  - entries move within their section (a place to the top, a bookmark, which rewrites the bookmarks file);
  - whole sections move (Devices above Places and Bookmarks, a section to the bottom);
  - a section collapses to its header and expands again;
  - the order survives a refresh, other windows show the same, the change is on disk before it's reported to other Kestrels, and one from another Kestrel is picked up.
- **Which mounts are shown** (GIO's rule): in the home folder, /media and the user's /run/media; not inside a hidden folder, the home folder itself, /mnt, a system file system or another user's.
- **When a recent server counts as connected:** a mounted share, or inside one.
- **The Mounts section**, with mounts added to the mount table (`KESTREL_TEST_MOUNTS`) and two recent servers:
  - lists the mounts by place and then the servers, leaving out one Devices lists;
  - names a mount after its folder, with what it is in its tooltip;
  - greys a server that isn't connected ("photos on nas");
  - saves a mount moved within it, and collapses;
  - Remove from Recent Servers takes a server out of it and the saved list, and tells other Kestrels.
- **Drives aren't polled:**
  - left alone for 7 seconds (once the first answers are in), no drive is asked anything;
  - a drive mounted shows and one unmounted goes as soon as the mount table changes;
  - a disk's size from /sys is lsblk's (skipped where no disk is mounted);
  - when a job ends, the free space is asked again;
  - a mount that's in the mount table only after the sidebar's refresh, with no other event, still shows; one mounted while mount changes keep coming every 100 ms still shows (a refresh put off by each change never would).

### pinned

**Pinned items and folder sorts.**

- **Pins:** a pin marks an item in its folder without adding it to Starred, is saved in `pinned.json` and reported to other Kestrels, and one from another Kestrel is picked up.
- **Pinned & Starred First:**
  - puts pinned and starred items first, each group in the sort order (also descending, for a new file, and after leaving the folder and coming back);
  - with it off the folder keeps its order, and turning it off is saved;
  - selecting by path still works.
- **Folder sorts:**
  - sorting a folder sorts only it (other folders and the default stay as they were);
  - saved in `sorts.json`, kept when coming back;
  - shown by, and re-sorting, other tabs on that folder;
  - reported to other Kestrels, and one from another Kestrel is picked up.
- **Apply to Subfolders** gives every folder below (and none outside) the sort; **Set as Default** sorts folders without their own sort, and the others keep theirs.

### groups

**Grouping by date.**

- **Which period a date falls in:**
  - each period in turn; the week starting on the locale's first day; a week that began last month;
  - January (last month is December, the rest of last year is its year);
  - going back in time never returns to a newer group;
  - Group by Day's key and title per date (Today and Yesterday named).
- **The date taken:** a photo's EXIF DateTimeOriginal, a video's movie header, a PNG's Creation Time (all built in the test), none for a file without one.
- **A grouped folder:**
  - by period: its items under headers newest first, each group in the chosen sort (name both ways, size); the oldest group first when sorted by Modified ascending; its items listed in that order without the headers;
  - by day: a header per date;
  - by Date Created: when the files were made rather than modified (skipped where the file system keeps no creation times);
  - by Date Taken: photos and videos go under when they were taken once read, the rest under their date created, and that choice is saved;
  - Starred (the results model) is grouped too.
- **Headers:**
  - Select All leaves them out;
  - clicking one or pressing Enter on it collapses and expands its group (the header says so, the folder still counts the items); selecting an item of a collapsed group opens it;
  - in the grid a header takes a whole line and its group starts on a new one; in the list it spans the columns;
  - a file dropped on a header goes into the folder.
- **Live changes:** a new file appears in Today; a group whose last item goes goes too; a file changed today moves to Today and stays selected.
- **Saved:** grouping is saved with the folder's sort (another folder isn't grouped, coming back it is); Set as Default makes it the default.
- **Collapsing from anywhere in a group:**
  - each open group ends with a footer naming it and counting its items, which isn't selectable; clicking it collapses the group and makes its header the current row;
  - Ctrl+Left on an item collapses its group and Ctrl+Right expands it;
  - an item's menu has Collapse This Group, and empty space's menu (and the Sort menu) Collapse / Expand All Groups;
  - collapsing a long group (150 items) from its footer brings its header, out of view before, into view.

### slow

**Tapes and floppy disks (slow drives).** Folders marked as a tape and a floppy (`KESTREL_TEST_SLOW`), with a statfs that waits like a busy tape's (`KESTREL_TEST_STATFS_DELAY_MS`).

- **Recognised** with their mount point, listed in the mount table and the sidebar; a snap's small loop device isn't taken for a floppy.
- **The window never waits on a busy tape:**
  - asking its size doesn't hold the window (sidebar, status bar, Properties, Overview), and the size comes when the drive answers;
  - opening a checksum file doesn't wait for its read (a FIFO standing in for a seeking tape), and Verify Checksums opens when it's read;
  - while the tape is busy seeking (every stat on it waits), selecting files there and opening a checksum file there don't hold the window.
- **Nothing read from a tape unasked:**
  - no thumbnail, date taken, GIF playback or image details (the info panel says why) until previews are allowed for it; then they are, in the background;
  - Properties doesn't read a tape file to name its type;
  - GLib's type of a tape file (Open With, opening, Recent) comes from its name, not its contents.
- **Copying off a tape:** a folder or files are read in tape order (LTFS's partition and start-block attributes), saying it's positioning the tape.
- **Copying onto a tape:**
  - a copy to a tape another job (in the queue) is using waits, saying so;
  - afterwards its index is written (LTFS's sync attribute); LTFS's index sync is read from a stand-in ltfs command line;
  - more than 1,000 small files ask first; a few don't;
  - it logs a line every 5 seconds (the time, the tape's speed or that it waits for the buffer, the source's, the buffer, how far it is), while the buffer fills and while the tape writes.
- **The Overview** shows the tape by its volume name, as a tape.
- **The tape write buffer:**
  - its size from the memory figures (a stand-in /proc/meminfo) and the settings; what's safe (half the memory available at most, the share kept free, the 16 GB limit only where it's safe);
  - every file whole and in order through it (also larger than it); skipped and changed files handled;
  - fill first, then refill-and-burst below the drive's lowest streaming speed, or carry on within its speed-matching range (a throttled source);
  - a copy onto the tape folder writes nothing until the buffer is full, then the files whole and in order, and logs the buffer's figures;
  - pause pauses the reading; ✕ while filling leaves nothing; a file that doesn't fit isn't started.
- **Writing onto a tape** (seen with inotify):
  - a new file is written under its own name with no part file;
  - replacing a file there still goes through a part file renamed over it, as does a new file onto a floppy;
  - a name on the tape that's taken is kept;
  - a write that fails part-way (a file-size limit) and a cancel while it writes leave no half-written file and no part.
- **When a tape is asked its size or health:**
  - not before the tower has told the process the other Kestrels' jobs (as in a process that hasn't joined it yet), and on its own once it has;
  - not while a job uses it; again once the job has ended.
- **Other programs during a tape write:** GNOME's low-disk-space check skips the tape (GNOME's settings kept in memory), and its list is as it was afterwards, a tape the user put there staying; a system monitor that's running is named in the job's log, once (a stand-in /proc).
- **Writing with dd instead:**
  - the question (a free window) marks only the jobs onto the tape; Cancel starts nothing; "Don't ask again" saves the setting;
  - dd writes the file whole, with its command and output in the job's log;
  - a dd write that fails part-way (a file-size limit) leaves no half-written file.

### jobs

**The job queue, the Jobs window and the Tower window.**

- **The scheduler:**
  - by drive: a job waits while a running one uses one of its drives; jobs on one drive start in queue order and a later one doesn't overtake; a paused waiting job holds nobody up; Start Now starts anyway;
  - one at a time;
  - all at once: every waiting job but a paused one starts, also on a drive in use; a copy on a busy drive starts at once;
  - unknown modes are by drive.
- **Drive ids:** paths on one drive share one (also a file not made yet), a tape is its own, a partition counts as its whole disk, and a job's many items give each drive once.
- **In one Kestrel (no tower):**
  - a job waits for another on its drive, saying so, while one on another drive runs, and runs when the drive is free;
  - one at a time makes a job on another drive wait too;
  - a cancelled waiting job ends without running;
  - Start Now; moving a job up; Start New Jobs Paused.
- **Pausing:** a copy (its part file stops growing, then it finishes) and a program a job runs (stopped, continued, ended on cancel).
- **Steps and log:** a copy's steps, and its log kept after it ends, ending with how long it took.
- **What jobs log:** a size count's what it counted and found; Move to Trash each item; a job that only reports gets its progress in its log while the log is quiet, now and then; a stopped one ends with when it stopped.
- **Saving logs** (off by default): nothing saved while off; on, a file per job in the day's folder with its title, outcome, times, steps and log; a write failing part-way leaves nothing under the name and no part file; pruning by age, then by size (never today's, never other files).
- **The Jobs window** opens from the job panel and lists running, waiting and finished jobs; Delete cancels the selected job (not the main window's Move to Trash). Verify copies: off for a copy by default, turned on for a waiting one (which then reads its copy back), not offered for a job that copies nothing.
- **Through the tower:**
  - another Kestrel's job holds a lane ours waits for (one queue); a Kestrel that leaves frees its lanes;
  - another Kestrel pauses and resumes our job; everyone hears the queue;
  - the tower's Status and UndoList;
  - the Tower window shows the status and the messages passed on.
- **The Tower's Windows tab:** each window's size, minimum, border, screen, recent resizes and children wanting more room, saved to a file.
- **A paste queued behind another job:**
  - its title names how much and where to;
  - the copied files leave the clipboard;
  - if its destination is moved while it waits, it fails once with a message saying so (nothing copied);
  - its log starts with what started it, in which window, when, from where to where, and how long it waited for which job.
- **Jobs belong to Kestrel:**
  - closing the window that started one doesn't ask or stop it (another window's status bar shows it);
  - the last window asks (exit and open the Jobs window, or stop all jobs), and the Jobs window then opens as a window of its own;
  - a job the user sees keeps Kestrel running and a quiet one doesn't, so with every window closed Kestrel's event loop runs until the job ends, then quits.

### theme

**Following the desktop's theme and settings.**

- **Where the settings come from:**
  - with Qt before 6.5 (Linux Mint 22), the GTK theme's named colours become the palette; a theme without the basic colours changes nothing;
  - on Cinnamon (Linux Mint), its own settings are used for the wallpaper, file history and icon theme (and only the one wallpaper picture it has); other desktops use GNOME's;
  - on KDE Plasma (Kubuntu), its config files: a setting is read from the user's file (its group, a key with KDE's `[$e]` flags, not a group in a group of the same name), then the system's; the icon theme is Plasma's when Qt has none (without KDE's Qt integration); Set as Wallpaper uses `plasma-apply-wallpaperimage`; Open Terminal tries Konsole first; Recent Files' "Do not remember" turns File History off, remembering all or some apps' files keeps it on; on GNOME, Open Terminal and Set as Wallpaper stay GNOME's.
- **Light and dark:** palettes are told apart; Overview cards stand out from the background and error text stays readable in both.
- **When the palette changes** (a light/dark switch, another theme):
  - registered updates run once; a deleted widget's update is dropped;
  - stylesheets that use `palette()` take the new colours, and so do the sidebar's headers and the Overview's cards.
- **Folder colours:**
  - the default folder colour (also in folder previews) follows the accent, unless a colour was chosen in Preferences;
  - GNOME's accent colour setting (GNOME 47+; skipped on older ones), once chosen, comes before the theme's, and folders follow it when it changes;
  - a folder without images is drawn in the default folder colour like the others (the theme's icon only with folder previews off);
  - a special folder (Downloads, Home…) gets its symbol on it, in a shade that stands out on any colour, also white and black (skipped if the icon theme has no symbolic folder icons);
  - on the Overview, a bookmark that isn't there (a drive not connected, a folder that's gone) is a faded folder in the default colour, a network one a folder in it, not the theme's icon.
- **Separate caching** (Preferences → Privacy): on, a thumbnail is made and kept in Kestrel's own cache folder, and the shared cache is neither read (another app's thumbnail of the file is ignored) nor written; off again, one kept in Kestrel's folder is still used and a new one goes to the shared cache; Delete All Thumbnails deletes those in Kestrel's folder too (and its own in the shared cache), after which they're made again into the shared cache.
- **Generating folder previews:**
  - Generate Folder Previews makes previews for the folder and the folders directly in it (not deeper), and its recursive form for every folder below, both without a thumbnail for every image, as Generate Previews Recursively makes (Generate Previews: only the folder's own files');
  - a preview build finishes scanning the tree before most previews are made;
  - nothing inside Kestrel's own cache folder gets a thumbnail or folder preview, from a view or a preview build (on a folder in it or on `~/.cache` above it).
- **Preview builds:**
  - each Generate / Regenerate is a job of its own (two at once both queued);
  - Generate keeps previews already made; Regenerate makes them again (this folder's files and its and its subfolders' previews, nothing deeper; folder previews here and recursively; everything recursively);
  - ✕ stops a preview job, also after its walk;
  - the Previews submenu.
- **Thumbnails and folder previews with two windows of one Kestrel:**
  - a job per pane and folder (its title, total and window), listed in the Jobs window's own lower part;
  - Pause holds it;
  - leaving the folder lowers it (another window's newer ones come first, it goes on after; going back raises it);
  - it waits while another job uses its drive;
  - a lowered one stops after the time set in Preferences, keeping what it made;
  - Stop isn't undone by the view drawing the folder again;
  - a window closing stops its own and not another window's.
- **The thumbnailing modes:** paused (nothing made, listed as paused), waiting for the drive, and one per drive (running beside another job; a second folder's job on the drive waits for the first).

### chooser

**Kestrel as the system's file chooser.** Requests come over D-Bus as the desktop portal sends them.

- **On X11** the chooser becomes the app's dialog (the window id is read from the portal's handle).
- **Save:**
  - opens a Kestrel window in the requested folder with the suggested name and the app's title;
  - the file goes back as a `file://` URI; saving over a file asks first;
  - double-clicking a folder goes into it; the next dialog starts where the last one saved;
  - saving several files puts them in the chosen folder;
  - Save is off on the Overview and Starred, and on again in a folder with nothing selected.
- **Open:** shows only the chosen file type (folders stay), chooses a file on double-click, returns several with "multiple", and a folder when choosing folders.
- **The window:** opens smaller than a main window (never at its saved, perhaps maximized, size) and with smaller icons, and keeps its own view settings: zooming or showing hidden files there leaves the main windows alone, and the next chooser starts from them.
- **Every other setting is the main windows':** folder previews are read from the main windows' setting (not a `chooser/` copy an earlier version left), and turning them off in a chooser turns off the main windows' setting; an open chooser follows a setting changed meanwhile (`apply_settings`), one of its own view settings only by its `chooser/` key, which applies to it at once, and one it has no own value of yet by the main windows'.
- **Cancelling:** Cancel, closing the window and the app's Request.Close answer "cancelled".
- **Understood:** MIME-type filters and GTK button labels.
- **Free names:**
  - download numbering starts at (1), keeps a free name, and skips names already given out;
  - a suggested name taken where the window opens becomes the next free one; the original comes back in a folder where it's free, and the next free one is found on coming back;
  - a name the user typed isn't changed;
  - an app saving over a file keeps its name, and Save asks first;
  - several files saved at once each get a free name (also from each other) without a Replace question, and the window says how many.
- **Save locations:**
  - a main window's Overview has none;
  - a Save window starts in the app's folder unless set to start on its own Overview, which then shows the save locations first;
  - one added, moved and removed on the page is saved and shown; clicking one goes there, ready to save;
  - an app saving over a file still opens in its folder, and an Open window in the app's.

### admin_helper

**The admin helper, the part that runs as root** (`kes-admin-helper`). It runs as the normal user (no pkexec) and gets requests over its pipe, as Kestrel sends them.

- **Every operation works:** mkdir, touch, write, copyfile, copy, move, rename, symlink, hardlink, chmod, delete, cancel. Hardlink refuses a file that isn't the user's. Readdev reads block devices only, into a FIFO of the user's only.
- **Onto itself:**
  - moving or copying a file or folder onto itself (with or without merging) leaves it as it was, instead of deleting it as the destination it replaces;
  - moving or copying a folder into itself is refused;
  - merging a folder into a folder that contains it is refused, nothing copied or moved;
  - moving a file onto a hard link to it keeps the file.
- **A replacement keeps what it replaces until the new one is complete:**
  - a write that fails part-way (a helper whose writes fail past 1 MB, as on a full disk) keeps the old file or folder as it was and leaves no half-made copy;
  - a cancel stops a file's copy part-way (its progress counts bytes; the copy held there by `KESTREL_TEST_COPY_HOLD`), and ending the session part-way does the same;
  - copying or moving a folder onto another replaces it whole.
- **New names:** a copy or move to a new name keeps a file another program saves there meanwhile (or already had).
- **Merges** replace nothing by default (a taken name gets the next free `name-(n).ext`, folders are merged into); `"clash": "resume"` leaves the copies made before; `"clash": "replace"` replaces files with the same names.
- **Merges by contents** (`"clash": "hash"`) copy as Kestrel's do; a move leaves the identical originals in place and names them in `"identical"`, for Kestrel to put in the user's trash.
- **RAM disks:** mounting on a folder that isn't empty or isn't the user's, a size outside 1 MB to the memory, unmounting what isn't a RAM disk, and a mount unit for a path with `%` in it are refused before anything is mounted or written.
- **Names that aren't valid UTF-8** (a folder, a file, a symlink's target) reach the helper byte for byte.
- **Symlinks** inside a copied or deleted tree are handled as links.
- **Extended attributes:** a copy keeps a file's and a folder's when Kestrel asks (`"xattrs"`), and not otherwise.
- **Ownership:** what it makes (copies, new folders and the parents made for them, files, links) gets the owner of the folder it's made in, and a copy given another group loses its set-group-ID bit (seen through one of the user's other groups; skipped if there's none).
- **Refused:** relative paths; deleting, replacing, moving away, renaming or changing the permissions of top-level and home folders (checked with paths that don't exist, so nothing real is touched).
- **No escaping through symlinks:**
  - nothing reaches a "victim" folder through a symlinked folder, for any operation;
  - a folder swapped for a symlink while a delete runs (`renameat2` exchanges, for a few seconds) doesn't let the delete escape the tree;
  - Kestrel resolves the user's own symlinked folders before sending a request (for `chmod`, the whole path).
- **Onto a tape** (a `KESTREL_TEST_SLOW` folder, honoured when not root): a new file is written under its own name with no part file, replacing one there still goes through a part file, a name taken there is kept, and a write that fails part-way leaves nothing under the name.

### ui

**Menus and shortcuts, and the window's controls.**

- **The Link window** is a free window, with its two browsers inside it (not windows of their own, nor native ones).
- **Properties shortcuts in the right-click menu:** Calculate Folder Size counts the folder again (not the size remembered), Open Metadata opens it on the Metadata tab, and neither shows for a plain text file.
- **Every menu entry, compared with `tests/ui_actions.txt`:**
  - every entry, submenu and separator, with its shortcuts, in the main menu, the toolbar's menus and the context menus (empty space, a file, a folder, two files, a tab); an entry or shortcut lost when code moves is named in the failure;
  - entries that depend on what's installed (Open With apps, Send To, Network Sharing, the BleachBit entries, code editors) aren't listed;
  - after a deliberate change, `KESTREL_UI_DUMP=new.txt tests/run.sh ui` writes the new list for `ui_actions.txt`.
- **Screen readers:** every control in the window (buttons, the search box, the zoom slider, the file views and their column header, the sidebar) has a name a screen reader can say, also with the search bar, the list view and the info panel open (asking Qt's accessibility layer).
- **Drag and drop** (the drag events go where a real drag's go: the innermost widget under the pointer that accepts drops):
  - a file dropped onto a folder goes into it, in the grid and the list view, with the folder highlighted while the file is over it;
  - dropping items into a subfolder leaves the view where it was (grid, list, grouped);
  - files dragged from a view grouped by period or by day onto a folder in it move into it (the drag's data and actions as the view's own model gives them), in the grid and the list;
  - going back with the mouse's back button, moving the mouse while it's down drags nothing.
- **Dragging onto a tab:** resting there shows the tab (highlighted), a drop onto it goes into its folder, the drag goes on into a subfolder there, the Overview's tab takes none and the Trash's moves to the trash.
- **Dropping onto the sidebar:**
  - a bookmark, a drive (added to the mount table) and the Trash are highlighted with what dropping does ("Move to …", "Move to Trash"), and the drop moves the file there;
  - Recent, the Overview, a read-only drive and a bookmark whose folder is gone refuse, saying why, and start no job; a bookmark whose folder goes during a drag is still offered in that drag (each entry is looked at once), and refused in the next;
  - a recent server that isn't connected takes a drop, connecting first; Starred stars the files and leaves them where they are;
  - resting on an entry opens it in the pane.
- **The tab menu** (right-click on a tab): Duplicate Tab puts a copy with the same folder and back history right after the tab, Open in New Window moves the tab to a new window, Close Tab closes that tab.
- **The grid** is packed (each item in its cell, as many columns as fit) after zooming and at every window width. A right-click outside an item's icon and name gives the folder's menu.
- **Band selection:** a band dragged from empty space selects the items it touches, whichever way it's dragged, in the grid and the list, plain and grouped.
- **Ctrl+click after Select All:** three items deselected by Ctrl+click (press, then release) stay deselected while files change, the rows are re-sorted and a changed file moves to the top, and Cut takes only what's selected, in the grid and the list.
- **Layout and text:** the Jobs window's buttons are under the list they're for; a folder named “Tom & Jerry” shows as that on its tab and in the window's title.
- **Scans of `src/`:**
  - no `QStorageInfo` outside the Overview's background scan (it asks drives for their size, which waits on a busy tape or floppy);
  - no text passed straight to a widget or a message (`setText("…")`, `QAction("…")`, `warn(…, "…")`) without `tx()`, so it can be translated (like the modal-call one; `notr:` in a comment excuses a line).

### parsing

**Parsing modelled on Python's.** The expected results are Python's.

- `shlex_split` splits the way Python's `shlex.split` does (quotes, backslashes, empty words, which spaces count) and refuses the same broken input.
- The ordered JSON reader (used for exiftool's output and for AI-generation workflows) keeps the writer's key order through escaped quotes, `\u` escapes, braces inside strings and nesting, reads duplicate keys as `json.loads` does, and handles exiftool's `[{…}]`.
- The `KESTREL_STATS` report lists sorted names, counts, averages and peaks.

### search

**Searching: filters, and inside files.**

- **Filters:**
  - a file's type comes from its name (images, videos, audio, documents, archives, also split parts);
  - the size filter (larger, smaller, no folders) and the date filter (today, this year, a range of days; created when chosen, skipped where the file system keeps no creation times).
- **In the window:** a type alone (no name) here and with subfolders, combined with a name, a size, the date with the type; a new tab keeps the session's filters.
- **Inside files**, with ripgrep (skipped where it isn't installed) and with grep (a PATH without ripgrep):
  - the files with the text, any case, in subfolders, skipping binary and hidden files;
  - the first matching line and its number in the Match column;
  - not in subfolders unless asked; Match case;
  - a regular expression only when chosen; one that doesn't parse says why;
  - hidden files while they're shown;
  - ✕ ends the program reading the files.
- **The index** (localsearch's settings in a keyfile backend; skipped where they aren't installed): which folders it covers; Automatic uses it for plain words in a covered folder and reads the files otherwise, and reads them after all when it finds nothing.
- **Tapes:** nothing is read on a tape (`KESTREL_TEST_SLOW`), which the status bar says.
- **Progress and empty results:**
  - while a search runs, a progress bar shows and the view says “Searching…”;
  - one that finds nothing says “Nothing found” in the view (with the reason, for a regular expression that doesn't parse), with no window and no progress bar left, also when filtering the folder by name;
  - nothing is said over results; the view's message is checked as seen, above the list view.
- **Opening a result** at its matching line in an editor that takes one (a stand-in gedit as the default for text).

### viewer

**The image viewer and saving its changes.**

- **RAW photos the right way up:** a RAW file's orientation is read from DNG/TIFF (both byte orders), ORF, RW2, RAF (its preview's EXIF) and CR3 (its CMT1 box), with small files made in the test; a landscape preview of a portrait photo is turned by it (6, 8, and 5 and 7 mirrored), one that already has the photo's shape isn't (its tag not even read), and one with no tag is left as it is, not squeezed; a RAW's thumbnail an earlier Kestrel made isn't used (it may lie on its side), one made now is, and another app's is. (Reading a real RAW file needs the RAW image plugin, which the test systems don't have.)
- **Saving a rotation:**
  - a rotation and flip on top of an orientation tag give the right EXIF orientation;
  - a saved rotation (all 8 orientations × 4 turns × flipped or not) shows the image as the viewer showed it, by changing only the tag's two bytes;
  - exiftool adds a tag to a JPEG without one (skipped without exiftool);
  - a PNG is written again turned, exactly, keeping its text;
  - a rotation, a crop over the original or a new crop that fails part-way (a file-size limit) keeps the original and leaves no part file.
- **Straighten** turns a JPEG's pixels and sets the tag to 1 (skipped without jpegtran).
- **Crop and resize:** a crop is saved beside the original as shown, keeping the camera details with the tag set to 1; the next one gets another name and never replaces a file; a resize over a PNG keeps its text.
- **GPS positions** (south and west negative).
- **Where a photo was taken:** the info panel shows the GPS position above the file's size, date and folder, once; the place is put together from its sub-location, city, state and country, with the altitude.
- **Paint and Draw (E):**
  - the image opens at full size with the viewer's own keys off; pencil, rectangle, fill (with and without a tolerance), colour picker, highlighter and a dragged selection change the pixels they should and no others;
  - undo and redo one change at a time; Reset goes back to the image as opened;
  - Ctrl+S saves a new file and painting goes on in it, or Replace Original writes over the file; see-through pixels are white in a JPEG;
  - leaving paint mode or closing the viewer with changes asks first;
  - a save that fails part-way (a file-size limit) keeps the original and leaves no part file.
- **Following the folder:** an image that appears in it joins the list in its place without changing the one shown; hidden files (parts being written) don't.
- **Viewing:**
  - the next image decoded ahead at screen size, full size when zoomed to 100%;
  - double-click fit ↔ 100% with the zoom on screen; a touchpad pinch; Keep Zoom;
  - the filmstrip (click a thumbnail, T hides it, remembered);
  - the info panel's details, map link and histogram;
  - compare side by side and A/B with linked zoom;
  - compare over each other with a divider (from Compare in Viewer, or D): half of each, dragged either way, both zoomed together;
  - several selected images open in the folder's order;
  - the size, filmstrip and info panel remembered.
- **Scrolling:** the wheel over the info panel stays there (also at its top, where it can't scroll); over the picture it goes to the next image.
- **Sorting photos:**
  - star; move and copy to a folder, and to a recent one in one key;
  - Delete and Ctrl+Z putting the image back in the list, shown even when a read of it from before the delete ends afterwards;
  - the viewer's Move to Trash undoable.
- **Unsaved changes:**
  - saving a rotation when leaving the image (asked in a free window: Save, Always Save; always, never, Ctrl+S);
  - crop and resize previewed at once without writing the file (also turned, and on the screen-size copy), Esc undoing them, saved with Ctrl+S as a new file or when leaving the image over the original;
  - closing with an unsaved rotation asks first.
- **Its right-click menu:** all entries have ids in the default layout's order; a saved layout (hidden, moved to the top, out of Rotate and Edit) and Reset apply to it; Preferences → Menus offers it.
- **Wipe Metadata** (skipped without exiftool):
  - which files can be wiped (not raw files);
  - a copy beside the image without the camera details or GPS, keeping the orientation and the original's permissions; the next copy under the next free name;
  - the original wiped in place (keeping its permissions);
  - a PNG's text wiped with its pixels kept;
  - a file exiftool can't read left as it was;
  - a wipe that fails part-way (a file-size limit) keeps the original and no part file or half-made copy.
- **Dragging an image out:**
  - with the whole image in view a left-drag drags it out; zoomed in a left-drag pans and Alt+drag drags out;
  - what's dragged is the file (copy-only), its own JPEG bytes and PNG;
  - turned and not saved, a copy as shown in Kestrel's cache, the file untouched;
  - Ctrl+C puts both the picture and the file on the clipboard;
  - dropped into a folder on the same drive (through a folder model), it's copied, not moved.

### tools

**The file tools.**

- **Disk images:** Back Up Drive to Image's stream becomes the image byte for byte (for the user alone, no part left); no image when the drive wasn't read to its end, a write fails part-way or it's cancelled part-way; compressed and encrypted, it opens with its password. Which names are disk images, mounted from a copy, or mountable for writing; Mount Image in their menu only; never saved on the drive being read.
- **RAM disks and private mode:**
  - saving a persistent RAM disk makes its folder on disk match, and loading deletes nothing; a save that fails part-way or is cancelled leaves each saved file whole and no part file; one that came up without its files isn't saved over them;
  - its systemd units quote the program and expand nothing in a name or path; New RAM Disk is a free window that refuses unsuitable folders; ones whose time is over are forgotten at start;
  - private mode moves the caches, thumbnails and histories into memory, and leaving it deletes them.
- **Find Duplicates:**
  - what's grouped: identical files through subfolders; not a later difference, symlinks, hidden files or hard links unless asked;
  - keeping the oldest, newest or those in a folder;
  - replacing with hard links (failing part-way leaves the file whole);
  - the window from a folder's menu trashing the copies not kept (undoable).
- **Disk Usage:**
  - the count matches Properties' (an unreadable folder as empty, named); biggest first, small files together, small folders kept as a block;
  - taking an item out makes the folders above it smaller; the treemap's blocks fill the map by share, apart, not long and thin;
  - the window from a folder's menu (not a file's or several folders'): it counts, maps, lists, remembers the sizes for Properties;
  - going in and Back, an item's menu, Move to Trash taking it off the map (undoable);
  - a map at once from the sizes remembered; on a tape, counting only when asked; the Overview card's button.
- **Compare:** each kind of difference, a deep compare, the window and Copy to Right.
- **Sync:** the plan, a preview and sync with Kestrel's copy, deleting asked again, saved pairs, and rsync (a part-way failure leaves the old file; run again it completes).
- **Remembered syncs:** each sync that ran kept once per pair and found from either folder; Sync To… on the source or the destination filled in as last run, the right way round; a folder never synced as before; a remembered folder that's gone filled in with a warning, the older sync a click away; folders chosen before the lookup ends kept; the last five per folder, the same pair moved to the top, the saved pairs untouched.
- **Verify Signature:**
  - gpg's status lines and the plain words;
  - real keys: detached, clearsigned, trusted or not, no key, a changed or missing file;
  - opening a signature, and a signed SHA256SUMS checked and then its files.
- **Encrypt / Decrypt:**
  - gpg's key list (the keys that can encrypt, yours first) and packet list (a password, your key, someone else's, not encrypted), and the decrypted names;
  - real keys: with a password (a wrong one leaves nothing; decrypted again, the next free name), to your key as text, to someone else's (theirs, and failing leaves nothing);
  - failing part-way (a file-size limit) or cancelled: no file and no part left;
  - the menus, double-clicking an encrypted file (its password asked, then decrypted), and the Encrypt window (keys listed, differing passwords refused, to a key and your own).

### overview

**The Overview's choices, Starred and Frequent Folders, and drive health.**

- **Mounting** asks for a password (an encrypted drive's) or a question in a free window, and replies only when it's answered, once, as handled, with the password typed.
- **The sections' saved order:** shown and hidden, unknown ids dropped, sections it doesn't name added in their default place.
- **Health from udisks' properties** (a file standing in for udisks, `KESTREL_TEST_HEALTH`):
  - not available, not read yet, bad sectors, failing, healthy;
  - NVMe warnings and power-on hours;
  - a pool's worst drive; an unlocked encrypted volume matched to its drive;
  - the card's health line; the details in plain words (units, a value past its limit).
- **With drives added to the mount table** (`KESTREL_TEST_MOUNTS`):
  - the default sections;
  - a failing drive's card in red, a healthy NVMe drive's, a USB enclosure's "not available";
  - the failing drive notified once and remembered;
  - the health line opens Drive Health as a free window with the details; Properties shows the health; turned off, no health line;
  - the usage bar hidden and shown, free space as a percentage;
  - the system's other mounts (/boot) shown, and no system drives at all (skipped without a /boot folder).
- **Starred:** shows starred files and folders; a file opens in its app, a folder opens; an unstarred item leaves; sections in the order chosen; small and large cards.
- **Frequent Folders:**
  - folders opened are counted and saved; a save keeps another Kestrel's counts;
  - the most opened first; a folder that's gone isn't shown; Remove forgets it;
  - a save that fails part-way (file-size limit) keeps the old file and leaves no part;
  - nothing counted with the desktop's File History off (skipped without GNOME's privacy settings).
- **Preferences → Overview:** unticking a section hides it, Up moves one earlier.
- **Unmounted under a pane:** a pane in a folder on a drive goes to the Overview when the drive leaves the mount table, and Back returns to the folder; a pane on another drive stays; a pane in a share under GVFS goes to the Overview when GIO says a mount went and its folder is gone, not while it's there; a pane in an ordinary deleted folder stays.

### media

**Rotating image files and converting media.**

- **ffprobe and ffmpeg:** ffprobe's answer read (length, size, frame rate, tracks) and described; ffmpeg's encoder list; ffmpeg's progress read; times as seconds, m:ss, h:mm:ss.
- **The options built for videos:**
  - H.264 with a CRF from the quality and a preset from the speed;
  - sound copied when the container takes it and converted when not;
  - H.265 tagged for Apple;
  - a trim (and an end before the start refused);
  - turning with the shorter side scaled; a target size; copying as it is;
  - a missing encoder refused; sound only; GIF through a palette;
  - the Same-format preset; the settings read back whole.
- **Audio options:** the type a kept track goes into, a chosen track, cover and tags to MP3, Opus at 48 kHz without a cover, 24-bit WAV, the second loudnorm pass.
- **Outputs** never take a name that's there.
- **Rotate** (with jpegtran; skipped without):
  - a JPEG's pixels turned;
  - one turned by its tag turned on from how it's shown, with its tag set to 1 (needs exiftool);
  - one that isn't whole blocks refused unasked, then asked and trimmed;
  - one failing part-way (file-size limit) left as it was, with no part file;
  - a PNG flipped losslessly with its text kept.
- **Convert Image:**
  - a free window;
  - PNG to JPEG resized, white under transparency, the original kept;
  - to its own format, a new name;
  - the metadata carried into a PNG and the photo turned upright (needs exiftool).
- **With ffmpeg** (skipped without, or without libx264/libmp3lame):
  - Convert Video is a free window with the video's details; a changed option makes the preset Custom; the command shown;
  - the video converted beside it with no part left, the settings remembered;
  - stopped part-way and failing part-way (file-size limit): nothing half-made, and said;
  - Extract Audio: kept as it is (AAC → .m4a), or converted to MP3 with the original trashed;
  - Convert Audio on a folder: offers a folder beside it, converts into the same subfolder with its title and cover, the volume evened out.

### i18n

**Translations.**

- Every `translations/kestrel_*.ts` is built into the app (`:/i18n/kestrel_<language>.qm`) and loads, and none of its translations drops or adds a `%1` or `%n` of the text it translates.
- English is loaded at startup and gives a count's text its plural forms ("%Ln file(s)" → 1 file, 2 files).
- The last three skip without lupdate and lrelease (`qt6-l10n-tools`):
  - every count's text in the code (`translations/update.sh --extract`, through lupdate) has both English forms in `kestrel_en.ts`;
  - the pseudo-translation (`update.sh --pseudo`) is made and used;
  - in Properties → Metadata, Remove removes the tag a row stands for, also when its group is shown under another name, as a translation could (skips without exiftool).

### installer

**`install.sh` and `kes-setup`.**

- **`--default`:**
  - makes Kestrel the app for folders and `trash:///` (and `--uninstall` puts back the previous ones, such as Nemo on Linux Mint);
  - puts `~/.local/bin` on new terminals' PATH so `kes` works (added once; `--uninstall` takes it out of `~/.bashrc` and keeps the user's own lines);
  - installs the Show-in-folder service;
  - makes Kestrel the file chooser: the portal definition, its D-Bus service, and a portals.conf that keeps the desktop's other choices (a portals.conf the user had is changed and put back on `--uninstall`);
  - in a terminal, asks about the dock.
- **`--dock`** swaps GNOME Files for Kestrel in the dock, in the same place.
- **Running it twice** changes nothing.
- **`--uninstall`** puts back the previous trash handler and the dock, and doesn't touch a dock it didn't change.
- **`kes-setup` on its own**, as after installing the .deb (`kes` in `/usr/bin`, the package's menu entry and portal definition): `--default` points the D-Bus services at that `kes`, needs no sudo and leaves the menu entry and PATH alone; `--undo` puts everything back and leaves the package's portal definition.
- **`kes-setup` on KDE Plasma** (Kubuntu), where Dolphin opens folders and no app opens `trash:///`:
  - `--default` takes both, and makes Kestrel the file chooser with KDE's after it (not GNOME's), keeping the rest of KDE's portals.conf; with Dolphin open it says Dolphin keeps "Show in folder" until it's closed;
  - `--dock` swaps Dolphin for Kestrel in Plasma's taskbar through plasmashell's scripting (a stand-in `gdbus` answers for plasmashell and keeps the script, which must have no backslash: gdbus would read it as an escape) and remembers it; with a "default file manager" pin it says that already opens Kestrel;
  - `--undo` puts Dolphin back in the taskbar, gives folders back to Dolphin, and takes Kestrel's entries for `trash:///` out, rather than naming GNOME Files (not installed there);
  - where xdg-mime runs `qtpaths` on KDE (Ubuntu 26.04's), it finds it, with no "qtpaths: not found".
- **On GNOME**, `--default` installs and enables the drop focus extension (only enabling the package's copy after the .deb), keeping the user's other extensions; `--uninstall` and `--undo` take it out again.
- **`kes-setup --bleachbit`** writes BleachBit's cleaner:
  - only the user can change it (also run under umask 000: BleachBit ignores a world-writable cleaner), with no part file left, and it says BleachBit will ask once whether to trust it;
  - well-formed, following BleachBit's CleanerML schema (needs `xmllint`);
  - only naming Kestrel's cache, its lists (the remembered syncs too), the three history keys (with the image viewer's recent folders) and the save locations in its settings;
  - with BleachBit installed, its dry run in the throwaway home lists exactly Kestrel's files and changes nothing; the Cache option alone keeps the saved job logs and the Job logs option alone deletes only them; then a real clean empties the cache and deletes the lists, keeps a folder linked from the cache, GNOME's thumbnails, other apps' caches and every other setting (skipped while a Kestrel is running, since BleachBit won't clean then);
  - `--undo` removes the cleaner and leaves the user's own.
- **`--native-gtk`** (opt-in): `--default` alone doesn't set it, and says how to and which dialogs can't be Kestrel's; `kes-setup --native-gtk` writes `GTK_USE_PORTAL=1` and `GDK_DEBUG=portals` to `~/.config/environment.d/` (read back by systemd's generator where it's installed) and records it, says it takes effect at the next login, what else goes through the portal and what it can't change, and says so when Kestrel isn't the file chooser yet; `--undo` takes it out and keeps the user's own files there; `install.sh --native-gtk` passes it on and `--uninstall` removes it.
- **`kes-setup --install-optional`** (stub `dpkg`, `apt-cache` and `sudo`) asks apt to install exactly the optional packages that are missing and available, names the unavailable ones, and installs nothing when they're all there.

## Requirements

Everything `install.sh` needs to build, plus a few tools a normal Ubuntu desktop already has:

- `dbus-run-session` (`dbus-daemon`);
- `gio` and `gsettings` (`libglib2.0-bin`);
- `xdg-mime` (`xdg-utils`);
- `script` (`util-linux`).

## In CI, sanitizers, and the package

GitHub Actions (`.github/workflows/deb.yml`) runs `tests/run.sh` on Ubuntu 24.04 (a GitHub runner) and on Ubuntu
26.04 (a clean ubuntu:26.04 container, the tests run as a normal user) before building a .deb on each; a failing test on
either stops the run, so a change that only breaks on 26.04's newer Qt, GLib or tools is caught too. A push or pull request that only changes Markdown files doesn't start it. Each of these test jobs keeps its own ccache between runs (`actions/cache`), so only the files changed since the last passing run are compiled again. Two more jobs:

- **Sanitizers:** the whole suite with AddressSanitizer and UndefinedBehaviorSanitizer, on 24.04 and 26.04, which find
  memory errors (use after free, overflows) and undefined behaviour that a normal run can miss. Locally:
  `KESTREL_SANITIZE=address,undefined KESTREL_BUILD_DIR=build-asan tests/run.sh` (about 7 minutes). Leak checking is
  off: Qt and GLib keep a lot alive until exit. On Ubuntu 24.04 (GCC 13) the sanitizers can't start with a newer
  kernel's 32-bit address randomisation; CI sets `vm.mmap_rnd_bits=28`, and locally `setarch -R tests/run.sh` turns
  randomisation off for the run. GCC 15's (26.04) start without that.
  ThreadSanitizer isn't used: Qt and GLib aren't built with it, so it reports their own locking as races, and its
  runtime crashes when a test forks while threads run. Silencing those libraries would also hide races in Kestrel's
  own threads, which all start from Qt.
- **The package:** `tests/check_package.sh` installs each release's .deb on a clean system of its release (and 24.04's,
  which `stable` and `dev` serve to every release, on 26.04 too) and checks
  that it installs with its dependencies, that `kes`, the admin helper and `kes-setup` run, that its files are in place
  and the menu entry is valid, that the admin helper's root-only rules hold (a user's set-user-ID program copied into root's folder is root's and isn't set-user-ID; what it makes in the user's folder is the user's; no hard links to system files), and that removing it leaves nothing behind. Only a package that passes goes into the apt
  repository. It needs root and a throwaway system:
  `docker run --rm -v "$PWD":/src:ro ubuntu:24.04 /src/tests/check_package.sh /src/kestrel-explorer_….deb`
- **The apt suites** (`apt-check`, after the apt repository is updated): the same checks, with the package installed
  from the repository as a user's sources file would (`check_package.sh --apt REPO SUITE`, from a copy of gh-pages),
  after checking that the suite is there and signed with the published key: each Ubuntu release's suite on its own
  ubuntu:24.04 or 26.04 system, and `stable` or `dev`. A release Kestrel no longer supports keeps its frozen suites,
  checked on that release's system whenever the repository is updated.

## Running CI's tests here

`tests/ci-local.sh` runs CI's four test jobs (`test-noble`, `test-resolute`, `sanitizers-noble`, `sanitizers-resolute`) in Docker the way a GitHub runner runs them, all at once, and prints each job's result, failures and skipped checks. A pass on this machine's own `tests/run.sh` says little about CI: most of what has failed only in CI was timing, and this machine has many more and faster cores than a runner.

```bash
tests/ci-local.sh                        # every test job, on the working tree
tests/ci-local.sh test-noble             # only some
tests/ci-local.sh --head                 # the last commit, as CI checks it out
tests/ci-local.sh --cpus 2 --repeat 3    # a slower machine, three runs of the tests: brings out timing races
tests/ci-local.sh --only installer       # each job runs only these tests (after its usual build)
tests/ci-local.sh --print                # what each job would run
```

- **The jobs come from `deb.yml`:** every job with a step that runs `tests/run.sh`, and its own `run:` steps, shells and packages, so the script follows the workflow without being edited. `uses:` steps are left out (the checkout is a copy of the tree; the cache only saves compile time).
- **A runner's size:** each job gets 4 CPUs of its own (whole cores with their second threads, as Azure's vCPUs are) and 16 GB, like a GitHub runner for a public repository, so the build's `-j` and the timing of the tests' threads are a runner's.
- **A job on the runner's VM** (no `container:`) runs in a fresh `ubuntu:<release>` container with what the runner image has that the tests use (sudo, setfacl, zstd, zip…, and `/usr/share/doc`, which Docker's minimal image leaves out), as the user `runner` (uid 1001, passwordless sudo), its workspace and `/tmp` on Docker volumes (a real disk, as the VM's, not overlayfs). A job with `container:` runs in that image as root, its workspace (`/__w`) on a volume as Actions mounts it.
- **`sudo sysctl -w`** in a step can't be done in a container: it becomes a check that this machine already has that value (the 24.04 sanitizer job needs `vm.mmap_rnd_bits=28`).
- **The tree:** by default the working tree (git's files and new ones not ignored); at the end it lists what isn't committed, which CI won't have until it's pushed. `--head` tests the last commit instead.
- **Fresh each time:** base images are pulled again, and each job's container and volumes (`kes-ci-<job>`) are removed before it starts and when the script ends. Logs stay in a temporary folder it names (or `--logs DIR`).
- **What it can't copy:** the runner's kernel (a container has this machine's) and the VM's block devices, so the checks needing a mounted disk or partition (in `tools` and `devices`) may still skip here and run in CI. It needs Docker and `python3-yaml`.

## How the tests work

Each test is one small program in `tests/`, built from `test_<name>.cpp`:

- **It links the app's own code**: everything in `src/` but `main.cpp` and the admin helper is compiled once into `kes_objs` (the root `CMakeLists.txt`, with `-DKES_BUILD_TESTS=ON`), which `kes` and every test link. A test reaches the app's state through its headers (`common.h`: the window list, the thumbnail manager, `on_atc`, `handle_fm1`…). Only the version differs: `src/version.cpp`, compiled into each program, says "test" in the tests.
- **It drives the real code** (`fileops::start_ops`, `undo::undo`, `places::set_starred`, …) and checks the results on disk and in the windows.
- **`FakeFlight`** (`common.h`) plays "another Kestrel": a second connection to the bus that checks in with the tower, reports changes, calls tower methods and records everything the tower broadcasts.
- **Each test program can also act as the tower.** When a test's Kestrel finds no tower, it starts `<test program> --atc`, just as the app starts `kes --atc`.
- **Messages don't block the test.** No Kestrel window is modal, so an error message never holds up the code that showed it. Checks that expect one (`fileops`, `chooser`) find it among the visible windows (`shown_window<T>()` in `common.h`) and read its text.

## Adding a test

1. Create `tests/test_<name>.cpp` with `#include "common.h"`. Start `main` with the `is_tower` check (see the existing tests), then call `setup_app()`, use `check(ok, "what it means")`, and end with `finish()`.
2. Add `<name>` to the `foreach` list in `tests/CMakeLists.txt` and to `ALL` in `tests/run.sh`.
3. Say what it covers and why under the current version in [CHANGELOG.md](CHANGELOG.md) (as for any check added,
   changed or removed).

## Not covered

These need a real desktop, real hardware or a password, so they are checked by hand:

- whether GNOME on Wayland actually brings a window to the front;
- USB drives, phones and network shares;
- the admin session (`pkexec`);
- drag and drop between apps;
- what the UI looks like.
