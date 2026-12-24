# Competitive-Plutonium-Launcher
Launcher that downloads a specific version of Plutonium that is strictly designed for competitive games.

## Installing
1. Download the `competitive-pluto-launcher.exe` file from [here](https://b2.wtf/tools/competitive-launcher).
2. Use this to run the game from now on.

## Steam shortcuts

Sign in to Steam once to create a local profile. Turn on **Steam shortcut** in a game's settings to add its Plutonium Oldstable entry to the last-used Steam account. Turn it off to remove the entry. If Steam is open, exit it so the launcher can apply the change, then reopen Steam.

On Windows, **Restart Steam** appears when Steam is holding pending shortcut changes. It asks for confirmation because closing Steam may also close games launched through it. Keep the launcher open while Steam restarts.

The launcher creates a shortcut once the game folder is set or detected. The shortcuts run batch files in `Plutonium-oldstable`, which update the launcher, Plutonium and (if enabled) the game's tools before starting the game. Saving a new username, game folder, or additional arguments refreshes those files.

On Linux, run the launcher under Proton. If closing Steam also closes the launcher, run the launcher directly with Proton in its existing prefix while Steam is closed to apply pending changes. In Steam, choose the same Proton version in each shortcut's **Properties → Compatibility** if Steam has not selected it already. The shortcut reuses the launcher's Proton prefix where the Oldstable files are installed.

## Problem reports

When someone helping you asks for logs, open the launcher settings and press **Create** next to **Problem Report**. The report covers the Plutonium folder your active profile uses. Pick the crash, or the game if it wasn't a crash, choose where to save the zip, then send it to them. Make the report soon after the problem, because Plutonium overwrites old logs.

This is the [B2 Plutonium Reporter](https://github.com/B2ORG/B2-PLUTONIUM-REPORTER) built into the launcher, and the zip has the same layout. It contains Plutonium's logs, configs and crash dumps, checksums of its files, Windows crash events, power settings and information about your PC. Nothing is uploaded.

## Planned Features
- Automatically quarantine any files that should not be in the `raw` folders to prevent accidental invalidations.
