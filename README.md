<p align="center">
  <img src="assets/logo.svg" alt="FACET" width="380">
</p>

# Facet

Facet is a small Crystal PvP add-on for Minecraft Bedrock on Windows. It runs alongside OderSo and focuses on crystal features that OderSo doesn't have. It avoids OderSo's keybinds. The custom crosshair is the one intentional overlap.

Facet has no auto-totem, auto-crystal, autoclicker, or reach features. It sends only what the vanilla client would send to the server.

## Modules

**Crystal Optimizer** hides a crystal on your screen as soon as you hit it. Your next right-click can target the exposed obsidian about one ping sooner. If the server keeps the crystal in place, it reappears after the configured delay. The default is 400 ms. A delay slightly above your ping works well.

Some servers consider crystal optimizers an advantage. Check the server rules before enabling this module.

**Anchor Charge** shows a small bar below the crosshair when you look at a respawn anchor. It shows the anchor's charge from 0 to 4 glowstone. You can adjust the size and spacing and see a preview in the menu.

**Item Highlight** highlights totems in the hotbar, inventory, offhand, and chests. You can also highlight crystals, anchors, glowstone, and obsidian with a separate color for each item.

**Custom Crosshair** replaces the game's crosshair with the shapes from Monchi's crosshair module. Choose a cross, dot, circle, cross with a dot, T-shape, heart, square, diamond, triangle, pixel art made in the editor, or a PNG from the `crosshairs` folder. Options include a colored outline, rainbow colors, click color and pulse, movement and jump spread, rotation, continuous spin, and position offset. You can set it to change color when a player or mob under the crosshair is within hit range, or to invert the colors behind it like the vanilla crosshair. It appears when and where the game would normally draw its crosshair. Turn off OderSo's custom crosshair to use Facet's.

**Pop Animation** lets you resize, shorten, reposition, or hide the animation that plays when your totem activates.

**Instant Switch** removes the dip of the hand when you switch hotbar slots, so the new item is there right away. Only the animation changes. The slot switch itself stays vanilla.

**Clutch Lock** locks your inventory while a screen shows totems, so a misclick can't grab the wrong item while you re-totem. Only Shift+click moves anything. With an empty offhand that is only a totem, which the game puts into the offhand. Once a totem is there, Shift+click also moves totems, crossbows and XP bottles and refills crystals, anchors, glowstone, obsidian and ender pearls into the hotbar, where they keep their place. Facet only holds clicks back and sends nothing itself.

**Smooth FOV** eases the field of view change when you start or stop sprinting. Your mouse aim stays direct. You can also let the view widen a few degrees during fast mouse turns.

**Server Lag Fix** cuts frame drops on servers whose resource pack builds heavy UI, such as a busy chat or a custom HUD. Minecraft sets those elements up with fewer copies, and bursts of chat lines are spread over a few frames. You can also hide the server's popup texts above the hotbar.

**Settings Guard** keeps a copy of your Minecraft settings and resource pack list. If a Minecraft bug resets them on start, Facet puts your copy back.

## VSync and improved input response

Minecraft only uses its **Improved input response** while its own VSync is on. Facet gives you a switch for each, behind the gear in the launcher and on the **Info & Key** page in game. While Facet is loaded, both apply in the running game.

With VSync off and improved input response on, Minecraft's own VSync setting stays on and Facet sends every frame without sync, so you get both. The launcher writes the two values into Minecraft's `options.txt` while the game is closed. Without Facet, Minecraft then runs with VSync, so turn VSync off in its video settings if you stop using Facet. Until you touch either switch, Facet leaves both as Minecraft has them.

## Getting started

1. Start OderSo as usual.
2. Launch Minecraft.
3. Run `FacetLoader.exe`. Facet is bundled inside the launcher, so you only need this file. You can keep it anywhere and pin it to the taskbar. The launcher waits for Minecraft and OderSo before loading Facet.

Press **Right Shift** in-game to open the menu. You can change the key under **Info & Key**. Press **Ctrl+End** to unload Facet.

Facet starts in English and also supports German. You can switch languages under **Info & Key** or through the gear icon in the launcher.

Facet stores its data in `%LOCALAPPDATA%\Facet`.

- `latest.log` records the current game session and helps with troubleshooting. `previous.log` holds the previous session.
- `loader.log` records launcher and updater activity. `loader.previous.log` holds the previous launcher log.
- `bin` holds the `Facet.dll` extracted from the launcher. Old versions are cleared on the next launch.
- `config.json` stores enabled modules and their settings.
- `video.ini` stores your VSync and improved input response choice.
- `settings` holds the Settings Guard's copy of your Minecraft settings and pack list.
- `crosshairs` holds saved crosshairs as PNGs. You can add your own images up to 64 pixels across.
- The optional `sigs.json` overrides the built-in signatures. See **New Minecraft versions** below.

## Updates

At startup, `FacetLoader.exe` checks the GitHub Releases for `Lizziies/Facet` over HTTPS. When a newer version is available, the launcher shows a notice with **Update** and **Later**.

- The launcher downloads the new `FacetLoader.exe` over HTTPS from this repository. Before replacing the old file, it verifies the checksum against `SHA256SUMS.txt` and checks the version number.
- The replacement uses the same path and filename, so your taskbar pin keeps working. The launcher then restarts.
- If Facet is loaded in Minecraft, your session keeps using that version until you restart Minecraft or press **Ctrl+End**. The launcher can then load the new version.
- If the update fails, the previous version is kept and `loader.log` records the reason.

## Download and build

GitHub Actions (`windows-latest`) builds the downloads under **Releases**. Download `FacetLoader.exe` to get started. The release includes a separate `Facet.dll` for automatic updates from launchers older than 0.3.6.

To build on Windows with Visual Studio 2022, run the following commands.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Both files are generated in `build\Release`.

## License

GPL-3.0. See `LICENSE`.

## New Minecraft versions

The signatures are listed in `sigs/sigs.json`, with an entry for each Minecraft version. Facet reads the version from the game executable and uses the closest older entry if the exact version is missing. Small updates often work with the existing signatures.

If a module is grayed out and marked **Not available** after an update, the log identifies the missing signature. Find the pattern in the updated game executable, add the new version with its pattern and offsets to `sigs/sigs.json`, then rebuild. You can also test the edited `sigs.json` by placing it in `%LOCALAPPDATA%\Facet`, where it takes precedence over the built-in file.
