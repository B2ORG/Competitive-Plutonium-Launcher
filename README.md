# [DOWNLOAD (COMING SOON)](#)

# Competitive-Pluto-Launcher
Launcher that downloads a specific version of Plutonium that is strictly designed for competitive games.

## Installing
1. Download the `competitive-pluto.exe` file from the `DOWNLOAD` button above.
2. Use this to run the game from now on.

## Roadmap
- [x] Automatically install/update from the Plutonium competitive branch (oldstable).
    - [x] Omit IW5 files, they are not needed for Zombies.
- [x] Imgui UI, similar to what prod is using.
- [x] Add Plutonium cinematic on startup.
- [x] Game selector
- [x] Display game info and play button (won't do anything just yet).
- [x] Self updating via B2 endpoints.
- [x] Global settings popup, button should be next to the corner buttons on the title bar, will contain non-game specific stuff:
    - [x] Startup cinematic toggle.
    - [x] In-game name editing.
- [x] Game settings popup:
    - [x] Choosing/editing game folders, with an option to scan for their Steam game folder.
    - [x] Option to run every game in "Compatibility Mode", which renames the bootstrapper to the game's original executable name from Steam, this helps with AMD driver timeouts and tool compatibility.
- [x] Reimplement launching, since it was stripped out during repurposing.
    - [x] Check for Plutonium updates before launching.
- [ ] Add loading indicator on the play button while in the launch process.
- [ ] Prompt the user to set/edit their in-game name on first start.
- [ ] Updater popup to show progress for both self and Plutonium updates.

## Planned Features
- Automatically download/update the latest required community patches for both WaW & Black Ops II upon launching those games.
- Ability to download every competitive tool per the user requesting it, will require communicating with Zi0's website for the latest versions of these files.
- Ability to add the client as a Non-Steam game with a single click, launching it like this helps. (https://developer.valvesoftware.com/wiki/Add_Non-Steam_Game)
- Add buttons for each game that link to it's Twitch category, with the text "Watch competitive players here!".
- Show locally installed Plutonium version somewhere.
- Additional launch arguments, such as the `-lgbtq` flag.
- Ability to set custom Plutonium install path.