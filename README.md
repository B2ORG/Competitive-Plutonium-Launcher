# Update (9/6/2026)
Very soon, this tool will be transformed into a simple and easy way to setup Plutonium for competitive games, downloading all of the latest required patches per the rules of each game, etc.

# Pluto-Compatibility-Fix
A fix for various things with Plutonium T5.

# [DOWNLOAD](https://gitlab.com/-/project/76092562/uploads/e894636697bfcbe724e4afe2950e602a/pluto-fix.exe)

## Installing
1. Make sure you have downloaded Plutonium and ran Black Ops on it at least once.
2. Download the `pluto-fix.exe` from the `DOWNLOAD` button above.
3. Use `pluto-fix.exe` to run the game from now on. You can run it from anywhere.

## Want to change your username?
1. Navigate to `%LocalAppData%/Plutonium`
2. Delete the `compatibility-config.json` file
3. Re-open `pluto-fix.exe`

## What does this fix?
- Tools such as the [Box Error Tracker](https://github.com/lveez/BO1-BOX-ERROR-TRACKER) not working.
- AMD Driver Timeouts.

## Why?
A lot of old tools for the game hard code the executable name `BlackOps.exe` or `BGamerT5.exe`, this causes them to not work on Plutonium.

Furthermore, AMD has hard coded the executable names `BlackOps.exe` and `BGamerT5.exe` into their drivers, which causes them to time out at random because Plutonium's executable name is `plutonium-bootstrapper-win32.exe`, causing all sorts of unexpected behavior (players report entire system freezes, monitors going black, etc).