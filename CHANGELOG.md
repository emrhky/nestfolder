# Changelog

## 1.1.2 (local audit build, experimental)

- Check the folder graph and full query results before publishing changes. Replace fixed installer row and home-page maps with count-based allocation.
- Run integrity checks inside transactions. Preserve the original SQLite type of the memory-card ID. Refuse incompatible app sets on restore.
- Stage DB, plugin, config and layout files. Check for concurrent edits, retain previous files through verification and attempt reverse rollback on errors. Leave Shell sidecars alone.
- Keep the native unregister path intact. An empty outer folder can remain. Issue #2 is still open.
- Guard vector copies, page identities, reference acquisition, preview slot reuse, nested creation callbacks, ID scans and hook lifecycle.
- Add host SQLite, mock filesystem and ARM regression tests. See [audit results](AUDIT.md) and [recovery instructions](RECOVERY.md) before testing.

## 1.1.1

**New**

- An inner folder shows a second, slightly smaller ring in ice blue, so you can see
  that you are one level down. To turn it off, create an empty file named `noring`
  in `ux0:data/nestfolder/` and restart.
- Installer: the main screen shows the installed plugin version and tells you when a
  new version is waiting to be installed.
- Installer: new LiveArea design.

**Fixed**

- Moving or deleting the last app of an inner folder no longer leaves an empty outer
  folder on the home screen when nothing else was in it.
- Uninstalling also removes the inner folder's small picture from the icon of the
  outer folder.
- Installer: restoring a layout could make the Vita rebuild its database at the next
  start, which lost the layout. The installer now checks `app.db` once more right
  before the restart and matches the backup to the current memory card.

**Notes**

- If 1.1.0 left an empty folder behind, put any app into it and drag it out again.
  The folder goes away.
- Tested on a real Vita on 3.65, together with livearea_nolimits.

## 1.1.0

**New**

- Works together with livearea_nolimits.
- Create a folder inside a folder: select an app in edit mode and choose
  "Create Folder", just like on the home screen.
- Drag an app out of an inner folder and it stays in the outer folder. To take it
  to the home screen, drag it out once more. If the outer folder is full, it goes
  to the home screen.
- Installer: "Saved layouts" keeps up to 5 copies of your home screen.
- Installer: every update first backs up `app.db`, `config.txt` and the old plugin.
  You can go back to the previous version or to the layout from before the update.

**Fixed**

- A folder that contains a folder can no longer be put into another folder. That
  made a third level that would not open. If you have one, drag the middle folder
  back to the home screen.
- An app dropped onto an inner folder shows up in its icon right away.
- An inner folder is removed when its last app is dragged out.
- Deleting the last app of an inner folder also removes that folder from the outer
  folder's list, not only from the screen.
- Installer: repairs damaged indexes in `app.db` ("missing from index
  idx_theme_time") instead of stopping.
- Installer: `config.txt` is left untouched when the plugin line is already there.
- Installer: safer when a step fails halfway or when restoring the first backup.

**Notes**

- Tested on a real Vita on 3.65, together with livearea_nolimits. The new dragging
  and "Create Folder" features turn themselves off if the Shell code is different
  on your firmware. If you use another firmware, please report how it went and
  attach `ux0:data/nestfolder/log.txt`.
- To turn them off yourself, create an empty file named `nodragout` or
  `nonewfolder` in `ux0:data/nestfolder/` and restart.

## 1.0.3

- Added support for retail firmware 3.60 through 3.74.
- Added support for devkit and testkit firmware 3.600.011 through 3.730.011,
  plus the mapped internal CEX, DEX and devtool SceShell variants.
- SceShell layouts are selected by segment sizes and stable code signatures;
  every private hook site is still validated before its feature is enabled.

## 1.0.2

- Nested folder icons now refresh without a restart. When you change the contents
  of an inner folder and go back, its icon is updated right away.
- The outer folder's icon now shows a small version of the inner folder's icon,
  like it does for apps. Can be turned off with `ux0:data/nestfolder/nosubicon`.
- Installer: Uninstall also clears the titleIds the plugin gave to folders
  (`FLDR` + 5 digits), after moving nested folders back to the home screen.
- Installer app (VPK): install / update, give titleIds to old folders,
  uninstall (moves nested folders to the home screen first), restore first backup.
  Detailed confirmation screen before every action, 5 s cancellable countdown,
  automatic restart.
- One-time backup of `app.db` and `config.txt` in `ux0:data/nestfolder/first_backup/`.
