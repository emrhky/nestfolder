# Installation, backups and rollback

**1.1.2 is a local test build.** Use a spare Vita or a fully recoverable test setup. The plugin can affect the Shell and the home-screen database. The reported hang when deleting a non-final game from an inner folder remains unresolved.

## Before installing

1. Close games and wait for downloads, installations and layout changes to finish. Use reliable power. Record firmware, current plugin versions, active taiHEN config and screenshots of every page.
2. Preserve a consistent backup of ur0:shell/db/app.db, both existing ur0:tai/config.txt and ux0:tai/config.txt, ur0:tai/nestfolder.suprx if present, and ux0:data/nestfolder/ on a separate computer. Use a quiescent environment. If there is a live journal or WAL, let Shell finish and recover normally. Do not discard sidecars or copy just a busy database. Keep a full device backup and copies of the existing installer and plugin.
3. Verify the copies are readable and compare hashes. On a duplicate of the offline DB, SQLite PRAGMA integrity_check should return ok. Keep backups for this device, account, firmware and memory card together. The installer's working copies are overwritten by later actions.
4. Check SHA256SUMS.txt against the local package. The VPK uses the upstream NESTF0001 app ID and can replace its app. The local version is 01.12. Do not install over newer upstream versions without reviewing changes.

## Install and test

1. Follow the upstream README prerequisites for taiHEN and unsafe homebrew. Install nestfolder.vpk in VitaShell. Open the installer, choose **Install / update**, inspect its proposed changes and confirm. Installing the VPK alone does not activate the plugin. Do not manually replace the SUPRX on a live Shell.
2. The installer targets ur0:tai/nestfolder.suprx and a single entry under *main in the active config. It prefers ux0:tai/config.txt when present. The first snapshot is under ux0:data/nestfolder/first_backup/ and update snapshots under before_update/. Preserve them separately.
3. Let the installer restart the system. Check ux0:data/nestfolder/log.txt for the 1.1.2 banner, recognized profile and enabled hooks. Do not interact with nested folders if navigation failed. Compare every home page with screenshots before editing. Test with replaceable homebrew first.
4. To reduce risk, create an empty file named nonewfolder under ux0:data/nestfolder/ before booting this build. This disables the non-atomic create-inside menu. Create folders on home and drag a leaf folder into another instead. Other upstream diagnostic flags include nodragout, nosubicon and noring. Move games to home before deleting them. A leftover empty outer folder is possible.

## Rollback

- For a binary regression use **Go back to the previous version** if a valid update backup exists. It restores the previous plugin only. Verify that version supports the layout. Restore a saved layout only with matching applications and unchanged metadata. A full DB restore can revert unrelated state. This build refuses different nonempty application title-ID sets or unreadable system metadata.
- For complete removal, make a current independent backup, free sufficient home slots, then run **Uninstall**. Confirm that every nested folder has moved to home after reboot. Do not delete or disable the plugin with nested content still present. Stock Shell can freeze when opening it.
- **Restore first backup** can replace both layout and configuration. It can undo other plugin edits. Inspect the backup first. A mismatched or unreadable database can prevent restore. Do not use database rebuilding as a recovery shortcut.
- If the Shell will not start, upstream recommends holding L during power-on to skip plugins. Avoid opening nested items while skipped. Preserve the current state, logs, first_backup, before_update, installer/orig.db, and any .nest_old and .nest_tmp siblings. An old file can be the last intact generation. A temporary file may be incomplete.
- After an interrupted swap, stop further writes. Inspect copies off-device, compare hashes and SQLite integrity, and recover a consistent set of previous files in an offline recovery environment where Shell cannot write. Preserve the originals and any recovery journal. If the active pathname is missing, the verified matching .nest_old is the prior generation. If both exist or consistency is uncertain, retain both for investigation. Never mix DB generations or overwrite an active database. Check plugin and layout compatibility before resuming normal boot.
