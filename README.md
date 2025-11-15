# Pluto-Compatibility-Fix
A fix for various things with Plutonium T5.

# [DOWNLOAD](https://gitlab.com/-/project/76092562/uploads/227507f7dacf4ce47ea168f40ec056b2/pluto-fix.exe)

## Installing
1. Download the `pluto-fix.exe` from the button above.
2. Use `pluto-fix.exe` to run the game from now on.

## What does this fix?
- Tools such as [TIM](https://download.magicbennie.com/BlackOpsZombies/TIM/) not working.
- AMD Driver Timeouts.

## Why?
A lot of old tools for the game hard code the executable name `BlackOps.exe` or `BGamerT5.exe`, this causes them to not work on Plutonium.

Furthermore, Plutonium's executable name is `plutonium-bootstrapper-win32.exe`, and since AMD has hard coded the executable name `BlackOps.exe` and `BGamerT5.exe` into their drivers, it causes them to time out at random, causing all sorts of unexpected behavior (players report entire system freezes, monitors going black, etc).