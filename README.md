# [DOWNLOAD](https://b2.wtf/tools/competitive-launcher)

# Competitive-Pluto-Launcher
Launcher that downloads a specific version of Plutonium that is strictly designed for competitive games.

## Installing
1. Download the `competitive-pluto.exe` file from the `DOWNLOAD` button above.
2. Use this to run the game from now on.

## Steam shortcuts

Sign in to Steam once to create a local profile. Turn on **Steam shortcut** in a game's settings to add its Plutonium Oldstable entry to the last-used Steam account. Turn it off to remove the entry. If Steam is open, exit it so the launcher can apply the change, then reopen Steam.

On Windows, **Restart Steam** appears when Steam is holding pending shortcut changes. It asks for confirmation because closing Steam may also close games launched through it. Keep the launcher open while Steam restarts.

The launcher creates a shortcut once the game folder is set or detected. The shortcuts run batch files in `Plutonium-oldstable`, which update the launcher, Plutonium and (if enabled) the game's tools before starting the game. Saving a new username, game folder, or additional arguments refreshes those files.

On Linux, run the launcher under Proton. If closing Steam also closes the launcher, run the launcher directly with Proton in its existing prefix while Steam is closed to apply pending changes. In Steam, choose the same Proton version in each shortcut's **Properties → Compatibility** if Steam has not selected it already. The shortcut reuses the launcher's Proton prefix where the Oldstable files are installed.

## Planned Features
- Settings:
    - Games: Option to download dxvk's `d3d9.dll` to install folder.
    - Prompt the user to set/edit their in-game name on first start.
    - Ability to set custom Plutonium install path.

- Misc:
    - Automatically quarantine any files that should not be in the `raw` folders to prevent accidental invalidations.
    - Add buttons for each game that link to it's Twitch category, with the text "Watch competitive players here!".