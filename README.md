<p align="center">
  <img src="assets/logo.svg" alt="FACET" width="380">
</p>

<p align="center">
  <b>A legit Crystal PvP client for Minecraft Bedrock on Windows.</b><br>
  Free and open source. Runs on its own or next to OderSo or Flarial.
</p>

<p align="center">
  <a href="https://github.com/Lizziies/Facet/releases/latest">Download</a> ·
  <a href="https://facet-client.pages.dev/">Website</a> ·
  <a href="CHANGELOG.md">What's new</a> ·
  <a href="https://discord.gg/WwBCaamDeF">Discord</a> ·
  <a href="https://github.com/Lizziies/Facet/issues/new/choose">Report a problem</a>
</p>

# Facet

Crystal fights are decided in fractions of a second, and most clients treat them like any other fight. Facet adds the small things a crystal player notices: a crystal that is gone the moment you hit it, the next totem glowing in a full inventory, an anchor you can read at a glance, an inventory you can't misclick in the middle of a clutch.

Around that it is a full client with 46 modules: zoom, freelook, your own crosshair, HUD displays, a HUD editor and profiles you can share as a short code. It runs on its own or next to OderSo or Flarial, and then keeps off their keys.

Facet stays legit. It has no auto totem, auto crystal, autoclicker or reach, and it never sends anything to the server that the normal Minecraft client wouldn't send.

## Modules

**Right Shift** opens the menu. Every module says what it does on its own page, has **Reset all** with an undo, and can get its own key: press it while you play, and a small card in the corner shows whether the module is on or off now.

### Crystal

- **Crystal Optimizer** hides a crystal on your screen the moment you hit it, so your next right click lands on the free block about one ping sooner. If the server keeps the crystal, it comes back after a delay you set. Some servers count this as an advantage, so check the rules first.
- **Anchor Charge** shows the charge of the respawn anchor you look at, warns you in its blast range and can keep glowstone from landing anywhere but on an anchor.
- **Item Counter** counts the crystals, anchors, glowstone, obsidian, pearls, golden apples and XP bottles you still carry and turns red when one runs low.
- **Fight Stats** shows a card after every fight: its length, your hits, the pops on both sides, your top CPS, your ping and the items it took. Your bests and the last 20 fights stay after the game closes.

### Totem

- **Item Highlight** makes totems glow in every slot, and crystals, anchors, glowstone and obsidian too if you want, each in its own color.
- **Inventory Lock** has three locks you switch one by one. Clutch Lock keeps plain clicks off your slots while a screen shows totems, so only Shift+click moves anything. Drop Lock holds back Q, and the third holds back the number keys in open inventories.
- **Pop Animation** makes the totem pop smaller, shorter, moves it aside or hides it.
- **Pop Sound** plays a sound of your choice for your own pops and another for everyone else's: one of 18, or your own `.wav`, `.mp3` or `.ogg` from the `sounds` folder.

### Combat

- **Instant Switch** removes the dip of the hand when you switch items. The switch itself stays vanilla.
- **Hitbox** draws hitboxes like F3+B in Java Edition, never through walls.
- **Hurt Color** changes the flash of players and mobs that take damage.
- **Bow Sensitivity** slows your mouse down while you aim a bow.
- **Block Hit** brings back the 1.7 sword block animation on your own hand.
- **Null Movement** decides what happens when you hold A and D together: the last key wins, or you stand still. Some servers restrict this, so it starts off.
- **Kill Effects** shows a marker, a burst, your streak and plays a sound when a player you fought dies.

### Visual

- **FOV Changer** goes from 30° to 160°. **Zoom** (C) follows the scroll wheel. **Smooth FOV** eases the change when you sprint.
- **FreeLook** (F) turns the camera around you while you keep facing ahead. **Snaplook** (V) shows you from the front while you hold it.
- **Minimal View Bobbing** keeps the camera still while you walk and your hand bobbing. It can also skip the tilt when you take a hit and hold the field of view steady.
- **Custom Crosshair** has 23 shapes, a pixel editor and your own PNGs, with outline, glow, dot, outer lines and a color change on targets.
- **Dynamic Lights** lights up the blocks around you while you hold a torch, a lantern or another light. Only on your screen.
- **Fullbright**, **Fire Height**, **View Model**, **Block Outline**, **Glint Color**, **Item Physics** and **Nametag** do what their names say, each with its own colors and sizes.
- **Motion Blur** and **Saturation** change the finished picture before the menu and the displays are drawn.

### HUD

- **FPS**, **CPS** and **Ping**, with 1 % lows, graphs, jitter and packet loss if you want them. Ping is read from the game's own traffic, so it sends nothing.
- **Keystrokes**, **ArmorHUD**, **Durability Warning**, **Inventory HUD** and **Module List**.
- **Chat** adds timestamps, search, copy and keyword highlights and stacks repeated messages.

### Utility

- **MC GUI Scale** sets the size of Minecraft's own HUD and menus freely.
- **Display Changer** switches to a fullscreen resolution such as 1440×1080 at your refresh rate and back when you leave the game.
- **Faster Inventory** turns off Minecraft's screen animations while you play.
- **Server Lag Fix** cuts frame drops on servers whose resource pack builds a heavy chat or HUD. On from the start.
- **Settings Guard** puts your Minecraft settings and pack list back when a Minecraft bug resets them. On from the start.

## Getting started

1. Download `FacetLoader.exe` from the [latest release](https://github.com/Lizziies/Facet/releases/latest). It is the only file you need: Facet is built in. Keep it anywhere and pin it to the taskbar if you like.
2. Start Minecraft, and your main client first if you use one.
3. Run `FacetLoader.exe`. It waits for the game and loads Facet once Minecraft is ready.

In game, **Right Shift** opens the menu. You can change the key under **Info & Key**. **Ctrl+End** unloads Facet.

Every category has its own panel. Left-click a module to turn it on or off and right-click it for its settings. Drag a panel by its header to move it, or right-click the header to fold it. Under **Look** you can pick the accent colour, make the panels more or less see-through and turn the animations off. The panels blur the game behind them and let less of it through over a bright world, so the text stays readable. The launcher takes the same accent and animations, and its settings (the gear) pick the accent as well.

The first time you open the menu, a short tour shows you around: the Facet panel, every category with what each of its modules does, and a module's window. **Info & Key** starts it again.

Under **Profiles** you keep your setup under names of your own and switch between them in one click, keys included. A profile holds your modules and their settings, the crosshair, the menu's look and where your displays sit; Server Lag Fix and Settings Guard stay as they are. **Copy code** turns your setup, or the parts you pick, into a short code that starts with `FACET1-`. A friend pastes it, even inside a longer text, sees what it would turn on, off and change, and loads it; **Undo** brings back what was there before. Codes leave your keys out.

**HUD editor** (in the first panel, or **Move on screen** on a display's page) puts every display where you want it: drag it to move it, pull a corner or scroll over it to change its size. It catches on the middle of the screen, a margin along the edges and the edges of the other displays, and draws a line where it lines up; hold Ctrl to place it freely, or turn on the grid. Arrow keys nudge the picked display, right-click puts it back, Ctrl+Z undoes. A small card under the picked display turns it on or off and sets its size and opacity. Dragging a size or opacity slider in the menu turns the menu see-through and shows the display at its spot, so you see the change where it will be.

Facet speaks English, German, Spanish, French, Italian, Portuguese, Dutch, Polish, Turkish, Russian and Ukrainian. On **Automatic** it takes the language of your Minecraft, or else of Windows. Switch under **Info & Key** or behind the gear in the launcher.

## Main client

Facet works on its own and next to a main client. With one in the game it takes none of its keys, refuses them when you pick a key, and rests the modules that would get in its way. If both have the same module, such as a crosshair or an FPS display, keep only one of the two on.

Pick your main client on the launcher's main page: **OderSo**, **Flarial** or **None**. On the first start the launcher picks the one installed on your PC. With a main client, the launcher waits until it is in the game before it loads Facet.

Camera and input stay with the main client by default: Facet then leaves VSync, improved input response and the frame timing to it, and FOV Changer, Zoom, FreeLook, Snaplook and Smooth FOV rest. If you want Facet to handle them, switch **Camera & input** to Facet behind the gear in the launcher. The crystal helpers, the crosshair and everything else work the same either way.

## VSync and improved input response

Minecraft only uses its **Improved input response** while its own VSync is on. Facet gives you a switch for each, behind the gear in the launcher and on the **Info & Key** page in game, whenever Facet handles camera and input (always without a main client). While Facet is loaded, both apply in the running game.

With VSync off and improved input response on, Minecraft's own VSync setting stays on and Facet sends every frame without sync, so you get both. The launcher writes the two values into Minecraft's `options.txt` while the game is closed. Without Facet, Minecraft then runs with VSync, so turn VSync off in its video settings if you stop using Facet. Until you touch either switch, Facet leaves both as Minecraft has them.

## Switching Minecraft versions

Servers don't all move to a new Minecraft version at once, so the launcher can switch between every version Facet supports. Click **versions ›** at the end of the first status line.

- Every version gets its own copy in `%LOCALAPPDATA%\Facet\versions` and starts with **Play**. Facet loads into it as usual.
- **Get** copies the version from your installed Minecraft when that's the one, so nothing is downloaded. Otherwise Facet downloads the official package from Microsoft's own servers and lets Windows install it. Windows checks that your Microsoft account owns Minecraft; Facet never ships or hosts game files.
- Windows can only keep one Minecraft installed, so the download replaces it. Facet copies your installed version first if it supports it. Minecraft from the Start menu stays on the downloaded version until the Microsoft Store updates it.
- Your worlds, packs and settings stay where they are. A world opened in an older version can lose blocks that version doesn't know, so before Facet starts a version older than the last one that ran, it copies your worlds to `%LOCALAPPDATA%\Facet\backups` (the last three backups are kept, worlds over 4 GB in total are not copied).
- A main client like OderSo starts its own copies of Minecraft, so a version started from Facet's launcher runs without it unless that client's launcher loads into a running game.
- The **×** next to **Play** removes a copy after a second click.

## Questions

**Is Facet allowed on servers?** Facet only changes what you see and holds back your own misclicks, and it never sends anything the normal client wouldn't. Still, every server makes its own rules, and some count crystal optimizers as an advantage. Read them before you turn Crystal Optimizer on.

**Does it cost FPS or add input lag?** With the menu closed and nothing on screen, Facet skips its overlay frame entirely. The log shows Facet's share of each frame once a minute; it is usually well under a tenth of a millisecond. Only Motion Blur, Saturation and Dynamic Lights can cost a little. They start off, and their pages say so.

**Which Minecraft versions work?** 1.26.65, 1.26.70 and 1.26.71. On 1.26.65, FreeLook, Hurt Color and Glint Color are not available.

**A module is grey and says "Not available".** A Minecraft update moved something Facet needs. The log names what is missing, and the next Facet update brings the module back.

**Something doesn't work.** [Report it](https://github.com/Lizziies/Facet/issues/new/choose) with your Facet and Minecraft version and the lines of `latest.log` around the problem.

## Files

Facet keeps everything in `%LOCALAPPDATA%\Facet`.

- `latest.log` records the current game session and helps with troubleshooting. `previous.log` holds the session before it, `previous-2.log` to `previous-5.log` the ones before that.
- `loader.log` records launcher and updater activity. `loader.previous.log` holds the previous launcher log.
- `bin` holds the `Facet.dll` extracted from the launcher. Old versions are cleared on the next launch.
- `config.json` stores enabled modules, their keys and their settings.
- `profiles.json` holds your saved profiles.
- `video.ini` stores your VSync and improved input response choice.
- `usage.ini` keeps the random number of the anonymous count and the day it last counted. See **Anonymous count** below.
- `settings` holds the Settings Guard's copy of your Minecraft settings and pack list.
- `crosshairs` holds saved crosshairs as PNGs. You can add your own images up to 64 pixels across.
- `versions` holds the Minecraft versions from the launcher's version switch, `backups` the world backups made before an older version starts.
- The optional `sigs.json` overrides the built-in signatures. See **New Minecraft versions** below.

## Updates

At startup, `FacetLoader.exe` checks the GitHub Releases for `Lizziies/Facet` over HTTPS. When a newer version is available, the launcher shows a notice with **Update** and **Later**. After an update, Facet shows what's new on the **Info & Key** page in game. The full list is in [CHANGELOG.md](CHANGELOG.md).

- The launcher downloads the new `FacetLoader.exe` over HTTPS from this repository. Before replacing the old file, it verifies the checksum against `SHA256SUMS.txt` and checks the version number.
- The replacement uses the same path and filename, so your taskbar pin keeps working. The launcher then restarts.
- If Facet is loaded in Minecraft, your session keeps using that version until you restart Minecraft or press **Ctrl+End**. The launcher can then load the new version.
- If the update fails, the previous version is kept and `loader.log` records the reason.
- **Beta updates** at the bottom of the launcher's settings decides about betas. On, as it is from the start, the launcher takes every new beta, and the release once it is out. Off, you stay on the releases and each new beta is offered once.

## Anonymous count

Facet counts its players to show whether people like it. Once a day, after Facet has loaded into the game, the launcher sends two things to the Facet website (`facet-client.pages.dev`): a random number made on your PC the first time, and its version. Nothing else is sent: no name, gamertag, server, settings, or anything about Windows or your PC. The website keeps only a hash of the number and the day, never your IP address. The request runs on its own thread in the launcher, never in the game, so it costs no frames, input or ping.

- Turn it off with **Anonymous count** at the bottom of the launcher's settings. That also deletes the number.
- `loader.log` notes `usage: counted for today` when a count went out.

## Download and build

GitHub Actions (`windows-latest`) builds the downloads under **Releases**. Download `FacetLoader.exe` to get started. The release includes a separate `Facet.dll` for automatic updates from launchers older than 0.3.6.

To build on Windows with Visual Studio 2022, run the following commands.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Both files are generated in `build\Release`.

## New Minecraft versions

The signatures are listed in `sigs/sigs.json`, with an entry for each Minecraft version. Facet reads the version from the game executable and uses the closest older entry if the exact version is missing. Small updates often work with the existing signatures.

If a module is grayed out and marked **Not available** after an update, the log identifies the missing signature. Find the pattern in the updated game executable, add the new version with its pattern and offsets to `sigs/sigs.json`, add its package and Microsoft's download links to `sigs/packages.json` for the version switch, then rebuild. You can also test the edited `sigs.json` by placing it in `%LOCALAPPDATA%\Facet`, where it takes precedence over the built-in file.

## License and credits

Facet is licensed under GPL-3.0, see `LICENSE`. It is not affiliated with Mojang or Microsoft.

It is built with [Dear ImGui](https://github.com/ocornut/imgui), [MinHook](https://github.com/TsudaKageyu/minhook), [nlohmann/json](https://github.com/nlohmann/json), [miniz](https://github.com/richgel999/miniz), [stb_image and stb_vorbis](https://github.com/nothings/stb) and [minimp3](https://github.com/lieff/minimp3). The menu uses Bricolage Grotesque, Instrument Serif and JetBrains Mono under the SIL Open Font License.
