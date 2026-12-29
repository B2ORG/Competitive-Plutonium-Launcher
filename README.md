# Competitive-Plutonium-Launcher
Launcher that downloads a specific version of Plutonium that is strictly designed for competitive games.

## Installing
1. Download the `competitive-pluto-launcher.exe` file from [here](https://b2.wtf/tools/competitive-launcher).
2. Use this to run the game from now on.

## Steam shortcuts

Sign in to Steam once to create a local profile. Turn on **Steam shortcut** in a game's settings to add its Plutonium Oldstable entry to the last-used Steam account. Turn it off to remove the entry. If Steam is open, exit it so the launcher can apply the change, then reopen Steam.

On Windows, **Restart Steam** appears when Steam is holding pending shortcut changes. It asks for confirmation because closing Steam may also close games launched through it. Keep the launcher open while Steam restarts.

The launcher creates a shortcut once the game folder is set or detected. The shortcuts run batch files in `Plutonium-oldstable`, which update the launcher, Plutonium and (if enabled) the game's tools before starting the game. Saving a new username, game folder, or additional arguments refreshes those files. With the experimental catalog, shortcuts can install only updates already prepared locally. Downloads completed during the shortcut’s startup checks can install on the same launch. Interrupted downloads restart on a later attempt.

On Linux, run the launcher under Proton. If closing Steam also closes the launcher, run the launcher directly with Proton in its existing prefix while Steam is closed to apply pending changes. In Steam, choose the same Proton version in each shortcut's **Properties → Compatibility** if Steam has not selected it already. The shortcut reuses the launcher's Proton prefix where the Oldstable files are installed.

## Problem reports

When someone helping you asks for logs, open the launcher settings and press **Create** next to **Problem Report**. The report covers the Plutonium folder your active profile uses. Pick the crash, or the game if it wasn't a crash, choose where to save the zip, then send it to them. Make the report soon after the problem, because Plutonium overwrites old logs.

This is the [B2 Plutonium Reporter](https://github.com/B2ORG/B2-PLUTONIUM-REPORTER) built into the launcher, and the zip has the same layout. It contains Plutonium's logs, configs and crash dumps, checksums of its files, Windows crash events, power settings and information about your PC. Nothing is uploaded.

## Experimental patch and mod catalog

The default build keeps the existing tool list and v1 updater. To try the B2 v2 catalog, run
`generate.bat --manifest-tools` and build the generated VS 2022 solution for Win32. This defines
`CPL_MANIFEST_TOOLS` for the launcher. Run `generate.bat` without the option and rebuild to turn it off.
The manifest build produces `competitive-pluto-launcher-v2.exe`. Its Release build
self-updates to the published launcher, which can return you to v1 while the preview is in testing.
Use Debug to keep the preview active.
Generating a manifest build downloads a pinned vcpkg checkout on first use and builds static
Win32 libraries for archive support. Players do not need an external extraction program.

**Use a separate test profile and Plutonium folder.** The preview shares profiles and game files with v1.
Returning to v1 can remove tools from shared install paths when v1 does not recognize a v2 selection.

### Browsing and installing tools

The preview loads `GET /api/gsc/v2/launcher?game=…` for each supported game. It caches the responses
for ten minutes and can reuse the last valid catalog and verified payloads offline.
Profile selections use project and variant public IDs. Known install
paths help migrate old selections. Within each category, the launcher follows the order of
`projects` in the manifest. The project's `mandatory` flag highlights required patches.
`POST /api/gsc/v2/launcher/updates` receives checksums of files found on disk. Profile choices
describe which tools to enable. The launcher identifies installed releases by matching file
contents against the catalog and updater responses, including files installed manually.
It keeps no installed-version database. It caches withdrawn definitions and replacement IDs
so older profile selections and delisted projects can still be resolved.

The catalog's ordered `groups` array supplies every category name and public ID. Each project's
`group` references one of those IDs. A delisted project stays in its installation group until
uninstalled. If an old catalog has a missing or retired group ID, the first manifest
group is used. Only populated categories appear. With no groups, delisted projects follow
the available projects in one list. The launcher remembers the selected category per game for
the session. Switching categories leaves profile selections, dependencies and updates unchanged.
When the labels no longer fit side by side, a dropdown lists all the categories.

An optional add-on references its parent project's public ID in `addon_for`. It stays visible
under its parent and has its own version and controls. Installing it also installs the parent
and applies both projects' requirements and conflicts. Uninstalling the parent removes its
add-ons in the same operation. Installing the parent alone skips the add-ons. Removing an
add-on leaves the parent installed. If a new release absorbs an add-on, mark the add-on
project as superseded by the parent when publishing that release. Simply taking it off
the launcher keeps existing installations on disk.

If installing a tool would uninstall other tools, the launcher lists them and their games
before saving the selection or downloading anything. Cancel or press Escape to keep the current
setup. Switching variants of the same tool needs no confirmation unless it removes another
tool. Uninstalling a parent also removes its dependents and add-ons without a second prompt.
If a replacement or variant switch fails, the original selection remains active.
Only one plugin project can be installed across all games. Installing another lists
the current plugin for removal.

The book icon beside a release opens the project's `docs_url` in the default browser. When it
is empty, the launcher links to the README of a GitHub or GitLab repository in `page_url`.
Projects without either link have no icon.

### Checking for updates

The window opens without a connectivity probe. Catalogs load in parallel, and each game's
installed patches are checked as soon as its catalog arrives. Four file readers prioritize
loose GSCs. Each project becomes usable once its files, variants, dependencies and conflicts
have been checked. Independent patches can be selected while maps are still checking.
If the server is unreachable, the panel shows
the last usable catalog as **Cached** or offers **Retry**.
Automatic checks normally run every ten minutes. They reuse B2 responses less than ten
minutes old, so requests to B2 can be up to twenty minutes apart. After a failure the launcher retries
after one minute, then every five minutes during a prolonged outage. Scheduled checks
pause while a game runs unless background updates are enabled.

Use the refresh arrow beside the installed count to reload all games and recheck installed
versions immediately. The current list stays visible while the requests run. Refresh leaves
installed files untouched and can prepare updates in the cache if automatic updates are on.

Each refresh reads installed files afresh, computing CRC32 and SHA-256 together. A patch
action skips unrelated maps and mods. Before changing files the launcher checks their contents
and holds them open against writes and deletion where possible. If it cannot keep a file open
or confirm its identity, it checks the contents again before moving it. Local verification
results are discarded when the operation finishes.

The launcher decodes a shared archive once per operation, even when it contains both a mod
and a map. It reuses prepared archives for updates and repairs, verifies their contents on use,
and retries a damaged cached archive once when online. If a freshly downloaded archive fails
validation, automatic checks skip that download until its file list changes, you press
Refresh or you restart the launcher. Background downloads have no fixed cache
size limit. When the server reports a download size, the launcher checks the free space on
the download drive. The production catalog caches downloads in `b2-v2/files` under the
launcher data folder. Installs use a temporary `.cpl-…` folder inside the Plutonium folder.
Leave space on both drives for cached downloads and the extracted files.
After a successful automatic update, the launcher removes private package downloads.
A complete catalog refresh removes cached files that no current release references.

### Launching a game

Play shows **Checking...** for the first second of startup. A patch update notice appears below
Play even if the patch is in another category. With the Plutonium client and selected game's
executable installed, the automatic Plutonium metadata request shares that one-second deadline.
An outage then allows offline play. If the Plutonium metadata request misses the deadline,
the launcher does not retry it automatically during that session.
Missing files, interrupted installations, active client
updates and manual retries still use the full updater. A timeout does not confirm that patches
are current.

The badge beside a patch shows its installed version, or the available release in gray
when it is not installed. A green check marks a verified install. Amber marks an update,
an unknown version or a variant that needs attention. Hover for details. For a single version, the **Update**
button shows the new release. For multiple variants, look in the description. Use **…** to uninstall or cancel a failed installation.
Long names and descriptions wrap as needed. Clicking Play with
outdated scripts, plugins or projects marked `mandatory` opens a confirmation for the selected
game across all categories. Optional maps and mods still show updates in their own rows.
**Review Updates** jumps to the first affected project. **Play Anyway** continues the usual
launch sequence. Escape and the close button cancel. The dialog also flags retired variants
that need a replacement. Steam shortcuts skip the outdated-patch confirmation. If a
quarantine or DXVK warning appears without a console, dismiss it to continue.

Play makes no patch requests. Even if B2 is unreachable or a check is still running, Play
uses the cached catalog and verified local files to apply the selected profile and prepared
updates. Without a local catalog, existing files stay in place. Play rechecks loose files
and skips independent large packages when no change is needed. If a cancelled installation or another launcher
still holds the tool lock after 100 ms, Play continues with the files on disk and retries
the selection at the next launch. Opt-in quarantine still runs at launch.
With automatic updates enabled, the launcher prepares mandatory projects first, followed by
scripts and plugins, then optional packages. It uses the manifest's install types and required
status regardless of category or project name. Dependencies, variants, conflicting projects
and shared destinations stay in one transaction. Other ready updates can install at Play
even if a separate download failed or is still running.

Play never waits for a background download. An incomplete update leaves the installed version
in place. Enable **Automatic Tool Updates** and turn off **Close on Launch** to reveal
**Background updates**. This per-profile option defaults to off. When enabled, downloads can finish
in the cache during play. The launcher verifies and installs prepared updates at the next
game launch. Otherwise Play cancels unfinished transfers.

Interrupted downloads restart from the beginning on the next attempt. The launcher
discards incomplete files and keeps previously verified downloads available.
Startup and refresh also clean up abandoned download and extraction folders after a crash,
even offline. The launcher leaves active transfers, rollback backups and unrecognized files alone.

The launcher also checks whether a game is already using this Plutonium installation,
including compatibility-mode and Steam launches. While it is running, the panel shows
**Game running** and disables file changes. Catalog checks and browsing remain available.
Closing the game alone does not install a prepared update.

Play can still spend time verifying and unpacking completed downloads locally.
An in-progress local file transaction finishes before launch. The launcher checks its own version alongside the Plutonium
update. A late launcher update waits for the launcher to be idle with the game closed.
Steam shortcuts skip a late launcher update. When the client check fails, startup uses local DXVK files.

A patch download that receives no data for 15 seconds stops and can be retried. The installer
verifies the complete replacement before changing the installed files.

### Legacy scripts

Plutonium also loads GSC files from `storage/<game>/scripts/<mode>` (T6 `zm`, T4 and T5 `sp`).
The normal update check includes GSC files in that tree and throughout the game's `raw`
folder, even when quarantine is off. It identifies renamed scripts by content. Updating or uninstalling removes verified old copies in the same transaction. New
installs, updates and repairs always write GSC patches to `raw/scripts/<mode>`.

A GSC can become a mod on the same project or through a replacement project. When the updater
matches the old script, Play warns about it even if the new mod is optional. The launcher stages
and verifies the mod before removing matching old scripts listed for removal. A failed download
leaves the old version playable. An unrecognized or edited copy is left alone.

**Repair** moves a verified legacy installation to the current folder without downloading
the script again. If both folders contain a verified copy, Repair removes the old duplicate.
A damaged script is eligible only at the exact former install location. When you select
Repair, the launcher verifies the replacement first and saves the damaged original under
`repair-backups/<session>/storage/<game>/scripts/<mode>/` in the Plutonium install folder.
Unknown files in subfolders are left alone by Repair.

### Quarantine unknown scripts

This per-profile setting defaults to off. Quarantine reuses the Plutonium CDN manifest
already verified by the client updater during startup. The launcher keeps it in memory
for that installation. A script such as `ranked.gsc` is exempt only at its official path
with matching content. Modified or relocated copies follow normal quarantine rules.
If the client check has not succeeded, uncertain scripts stay in place and the player
gets a warning. Play makes no additional network request.

When quarantine is enabled, the launcher includes CRC32 and SHA-256 checksums for
non-vendor `.gsc` and `.lua` files under each game's `storage/<game>/raw` folder in the
normal v2 launcher update check. This includes nested folders and Lua scripts that can load
with `fs_game`. Quarantine also covers GSC files in the legacy tree. Neither script scan
sends file names, paths or contents.

Play and Steam shortcuts recheck the selected game's files after applying prepared updates.
The launcher moves a script only when the game's updater explicitly returned both checksums
as unknown and the script doesn't match a current GSC patch in the manifest. An older version recognized
by the updater stays eligible for updates. Other B2 database entries grant no exemption.
If the check is incomplete, unverified files stay in place. This includes offline
launches when scripts need a fresh response from B2. Play offers to continue and
shortcuts report a warning. Use the refresh arrow to check again after adding or editing scripts.

To restore a file, open the Plutonium install folder from Settings and look in
`quarantine/<game>/<session>/`. Sessions ending in `-legacy` preserve the layout relative to
`storage/<game>`. Other sessions are relative to `storage/<game>/raw`. Move the file back
under the corresponding folder. Profiles sharing that installation
see the same files. Turn the setting off before launching with an unrecognized script.

### Projects and variants

Each project gets one row. A single variant uses the regular **Install** button. Two
variants get separate buttons, such as **HUD** and **No HUD** for B2FR. With three or
more variants, open the dropdown and choose an action to install, switch, update or
repair immediately. The menu scrolls after five entries. Use the **…** menu to uninstall.

Updates keep the installed variant while it is offered. If several choices remain and the
installed branch is ambiguous, the launcher waits for a choice. Hiding a branch on the same
release also requires confirmation.

To combine branches such as HUD and No HUD, publish a new release on the same project with
one install set in `version.files` and an empty `version.variants` array. A new release with
one named variant also works. When multiple installed projects or variants point to the same
release, the launcher offers one update. It verifies the replacement, removes matching old
files listed by the API, and installs the new release in the same transaction. Old
profile selections continue to resolve to the combined release.

### Installation contract

Each file supplies an `install_type` enum and an `install_name` basename. Mods and maps
also supply one `package` folder name. The launcher decides where to install each item
under the selected Plutonium installation. The display name can differ from the installed
name. Missing or unsupported types make that version or variant unavailable.

| Type | Local destination |
| --- | --- |
| `gsc` | `storage/t6/raw/scripts/zm/<name>.gsc` or `storage/<t4 or t5>/raw/scripts/sp/<name>.gsc` |
| `plugin` | `plugins/<name>.dll` |
| `mod` | `storage/<game>/mods/<package>/` |
| `usermap` | `storage/<game>/usermaps/<package>/` |

Only GSC patches can install into raw. Lua and CSC files cannot be installed there.
Names containing separators, drive or stream syntax, traversal or Windows device names
are rejected. Checksums and URLs never become installation paths.

Each file supplies an HTTPS download URL and the final file's CRC32 or SHA-256. The
matching entry in `version.downloads` declares whether the download is an archive.
Each URL is fetched once per operation. Direct files keep their bytes, including IWDs.
The launcher recognizes ZIP, 7z, RAR, TAR and gzip-compressed TAR (`.tar.gz` or `.tgz`)
by content. Use a single unencrypted archive with regular files and directories only.
The limits are 65,536 entries, 1 GiB per file and 4 GiB total uncompressed data.

Downloads and extraction stream to temporary files. A mod and a map sharing the same
archive use one extraction pass. Leave room on the installation drive for the download
and its unpacked contents until verification and installation finish.

- Loose scripts and plugins select an archive member by checksum. Its internal name has no
  bearing on the installed name. Other contents are ignored.
- For a mod or map, the launcher first looks for one folder named for the package
  containing every declared file by basename and checksum. Otherwise each declared
  file must match exactly once in the archive. The launcher uses their deepest common
  folder, which can be the archive root. At least one declared file must be directly in
  that folder. Split or ambiguous matches abort the install.
- B2 lists the required files for each variant. Repair restores those files, including
  `mod.json` if listed. The launcher keeps the package's subfolders and treats other
  data, such as unlisted loadouts, as editable defaults. It rejects packages that
  require Windows programs, shell scripts or shortcuts. It skips unlisted files of
  those types, logs their names and displays a warning on the project.
- A shared file alone does not identify an installed language. If a managed copy is
  damaged, the player can repair the language selected in the profile.
- The installer stages and verifies the files before replacing anything. For extra defaults
  absent from the manifest, it retains the original archive paths and SHA-256 hashes solely
  to protect player files during cleanup. Updates, repairs and variant switches
  add missing defaults and replace or remove unchanged defaults the launcher installed.
  They preserve player edits and pre-existing unlisted files from manual installations,
  even when those files match the shipped defaults. Uninstall leaves them in place.
  Conflicts with required files stop installation unless the player explicitly repairs them.
- Update checks send the observed installation-relative locations of listed mod and map
  files with their checksums. Loose scripts and plugins use checksum-only requests.
  The launcher never accepts a destination path from an update response.
- Put shared files in `version.files` and alternatives in `version.variants`, in display order.
  Each install combines the shared files with exactly one variant's files when variants exist.
  Keep the variant public ID stable across releases. For localized mods such as Strat Tester,
  put each language's `mod.ff` and `mod.iwd` in its variant with the same download URL
  for both files. The launcher identifies a package variant from its complete file set or
  the updater's match. Missing requirements,
  unsafe destinations and ambiguous packages appear as unavailable.

### Testing the catalog

After building Release, run [the fixture tests](tests/manifest_tools.cmd) from an x86 VS developer
prompt. They use a temporary install folder and a fake HTTP transport. Set `CPL_LARGE_ARCHIVE_TEST=1`
to include a streamed 2 GiB archive update. Allow at least 5 GiB of free temporary space.
