<p align="center">
  <img src="assets/logo.svg" alt="FACET" width="380">
</p>

<p align="center">
  <b>A small, legit Crystal PvP add-on for Minecraft Bedrock on Windows.</b><br>
  Free and open source. Made to sit next to your main client.
</p>

<p align="center">
  <a href="https://github.com/Lizziies/Facet/releases/latest">Download</a> ·
  <a href="https://facet-client.pages.dev/">Website</a> ·
  <a href="CHANGELOG.md">What's new</a> ·
  <a href="https://github.com/Lizziies/Facet/issues/new/choose">Report a problem</a>
</p>

# Facet

Crystal fights are decided in fractions of a second, and most clients treat them like any other fight. Facet adds the small things a crystal player notices: a crystal that is gone the moment you hit it, the next totem glowing in a full inventory, an anchor you can read at a glance, an inventory you can't misclick mid-clutch.

Facet doesn't replace your client. It runs next to it, keeps off its keys and does nothing it doesn't have to. With the menu closed and nothing to draw, it skips its overlay frame entirely.

Facet stays legit. It has no auto totem, auto crystal, autoclicker or reach, and it never sends anything to the server that the normal Minecraft client wouldn't send.

## Modules

Open the menu with **Right Shift**. Every module can also get its own key at the top of its settings: press that key while you play, and a small card in the corner shows whether the module is on or off now.

### Crystal

**Crystal Optimizer** hides a crystal on your screen the moment you hit it, so your next right click lands on the free block about one ping sooner. If the server keeps the crystal, it comes back after the delay you set (400 ms by default; a little above your ping works well). Some servers count crystal optimizers as an advantage, so check the rules first.

**Anchor Charge** shows a small bar under the crosshair with the charge of the respawn anchor you look at, from 0 to 4 glowstone. It can warn you when you stand in blast range of a charged anchor, and keep glowstone from landing anywhere but on an anchor.

**Item Counter** shows how many crystals, anchors, glowstone, obsidian, pearls, golden apples and XP bottles you still carry, hotbar, inventory and offhand together, with the icons of your texture pack. You pick the items and their order, a pill, tiles or plain numbers, and when it shows: always, while you hold one, during fights or only when something runs low. A count turns red at the number you set. Totems are left out, because OderSo already counts them.

**Fight Stats** shows a short card after every fight: how long it ran, your hits on players and on crystals, the totems you popped, your top CPS, your ping and the crystals, anchors, glowstone, obsidian, pearls, apples and XP bottles it took, with their icons. It counts your opponents' pops too, the ones the server reports for players you hit or crystalled, and can title the card with who won the pops. Numbers that beat your earlier fights light up in your accent, and the module's page keeps your last 20 fights and your all-time totals and bests, also after the game closes. A fight starts with a hit, a pop or a placed crystal or anchor and ends after a few quiet seconds (you pick how many), when you die or when you leave the world. You pick what the card shows, its size, where it sits and how long it stays. Everything comes from your own inventory, your hits and what the server tells the game anyway, so it sends nothing.

### Totem

**Item Highlight** makes totems glow in every slot: hotbar, inventory, offhand and chests. Crystals, anchors, glowstone and obsidian can glow too, each in its own color.

**Clutch Lock** locks your inventory while a screen shows totems, so a misclick can't grab the wrong item while you re-totem. Only Shift+click moves anything: with an empty offhand only a totem, which the game puts into the offhand. Once a totem is there, Shift+click also moves totems, crossbows and XP bottles and refills crystals, anchors, glowstone, obsidian and ender pearls into the hotbar, where they keep their place. Facet only holds clicks back and sends nothing itself.

**Pop Animation** makes the animation of a popping totem smaller, shorter, moves it aside or hides it, so it doesn't cover the fight.

**Pop Sound** plays a sound of your choice when a totem pops, on top of the game's: one for your own pops and one for other players'. Each is one of Facet's 18 sounds (Pop, Crystal, Sparkle, Harp, Arcade, Fanfare and more) or any `.wav`, `.mp3` or `.ogg` of up to 10 seconds in the `sounds` folder, with its own volume, pitch and a little variation so two pops never sound the same. Your own starts with the first frame of the pop animation, the others' as soon as the game hears of the pop. You can keep those to players you fought in the last few seconds, and let them climb a semitone with every pop of a long fight. The sounds play on a thread of their own and can overlap, so the game never waits for them.

### Visual

**Custom Crosshair** replaces the game's crosshair with your own: cross, dot, circle, cross with dot, T, heart, square, diamond, triangle, pixel art from the built-in editor, or any PNG in the `crosshairs` folder. Outline, rainbow, click color and pulse, spread while moving or jumping, rotation and spin are all there. It can change color when a player or mob is in hit range, or invert what's behind it like the vanilla crosshair. It shows up exactly when and where the game would draw its own. If your main client has a custom crosshair too, turn one of them off.

**Instant Switch** removes the dip of the hand when you switch hotbar slots, so the new item is in your hand right away. Only the animation changes; the slot switch itself stays vanilla.

**Smooth FOV** eases the field of view change when you start or stop sprinting, while your aim stays direct. It can also widen the view a few degrees during fast turns.

**Minimal View Bobbing** keeps the camera still while you walk, as if View Bobbing were off, but your hand and the item in it still bob. It needs View Bobbing on in Minecraft's video settings. With Flarial as your main client it rests, because Flarial has its own.

**Kill Effects** shows and plays something when a player you fought dies: a marker on your crosshair, a flash along the screen's edges, a burst of crystal shards, rings or pixel hearts, a line with your streak (KILL, DOUBLE KILL, ...) that you can move and resize, and a sound of your choice that goes up with every kill of a streak. Size, colour, timing and each part can be set, and a small marker and a sound on every hit are there too. The page shows it all in a little preview while you change it. It counts as your kill when you hit that player in the last seconds before they died, or they stood near a crystal you hit. Facet only reads the death the server tells the game about, so servers that send dying players straight back to spawn show nothing.

**Module List** shows which Facet modules are on, as a list under the Facet wordmark in a corner of your choice. Modules slide in and out as you switch them.

### Displays

**FPS** shows your frames per second. If you like, it adds the time a frame takes, your 1 % lows and a graph of the last frames in which every stutter sticks out in red. The number stays white, takes your accent or turns green, amber and red by speed, and changes four, two or one time a second.

**CPS** shows your clicks per second, left and right apart or added up, and your best this session. Clicks into the Facet menu don't count, and counting only looks at the input the game reads anyway.

**Ping** shows your round trip to the server, in green, amber and red from a limit you pick. Facet reads it from the traffic the game has with the server anyway: the server's own answers to the game's pings, and between them the acknowledgements every server sends, so it sends nothing and holds nothing back. If you like, it shows the jitter, the packet loss and a graph of the last seconds too, and its edge lights up when the ping jumps. In a world on your own PC there is no ping, and the display steps aside unless you keep it.

All three sit in the **Utility** panel and show as a bar like the Module List or as plain text. They stack in the top left corner, each under the ones above it, until you move them with **Move on screen**.

### Helpers

These two are on from the start and work in the background.

**Server Lag Fix** cuts frame drops on servers whose resource pack builds a heavy chat or HUD: Minecraft sets those elements up with fewer copies, and bursts of chat lines are spread over a few frames. You can also hide the server's popup texts above the hotbar.

**Settings Guard** keeps a copy of your Minecraft settings and resource pack list. If a Minecraft bug resets them on start, Facet puts your copy back.

## Getting started

1. Download `FacetLoader.exe` from the [latest release](https://github.com/Lizziies/Facet/releases/latest). It is the only file you need: Facet is built in. Keep it anywhere and pin it to the taskbar if you like.
2. Start Minecraft, and your main client first if you use one.
3. Run `FacetLoader.exe`. It waits for the game and loads Facet once Minecraft is ready.

In game, **Right Shift** opens the menu. You can change the key under **Info & Key**. **Ctrl+End** unloads Facet.

Every category has its own panel. Left-click a module to turn it on or off and right-click it for its settings. Drag a panel by its header to move it, or right-click the header to fold it. Under **Look** you can pick the accent colour, make the panels more or less see-through and turn the animations off. The panels blur the game behind them and let less of it through over a bright world, so the text stays readable. The launcher takes the same accent and animations, and its settings (the gear) pick the accent as well.

The first time you open the menu, a short tour shows you around: the Facet panel, every category with what each of its modules does, and a module's window. **Info & Key** starts it again.

Under **Profiles** you keep your setup under names of your own and switch between them in one click, keys included. A profile holds your modules and their settings, the crosshair, the menu's look and where your displays sit; Server Lag Fix and Settings Guard stay as they are. **Copy code** turns your setup, or the parts you pick, into a short code that starts with `FACET1-`. A friend pastes it, even inside a longer text, sees what it would turn on, off and change, and loads it; **Undo** brings back what was there before. Codes leave your keys out.

**HUD editor** (in the first panel, or **Move on screen** on a display's page) puts every display where you want it: drag it to move it, pull a corner or scroll over it to change its size. It catches on the middle of the screen, a margin along the edges and the edges of the other displays, and draws a line where it lines up; hold Ctrl to place it freely, or turn on the grid. Arrow keys nudge the picked display, right-click puts it back, Ctrl+Z undoes. A small card under the picked display turns it on or off and sets its size and opacity. Dragging a size or opacity slider in the menu turns the menu see-through and shows the display at its spot, so you see the change where it will be.

Facet speaks English and German. Switch under **Info & Key** or behind the gear in the launcher.

## Main client

Facet is built as an add-on for a main client and works on its own as well. It takes none of the main client's keys and refuses them when you pick a key. Where the main client already does something, Facet leaves it alone; the deliberate overlaps are the custom crosshair and the FPS, CPS and Ping displays.

Pick your main client on the launcher's main page: **OderSo**, **Flarial** or **None**. On the first start the launcher picks the one installed on your PC. With a main client, the launcher waits until it is in the game before it loads Facet.

Camera and input stay with the main client by default: Facet then leaves VSync, improved input response and the frame timing to it, and Smooth FOV rests. If you want Facet to handle them, switch **Camera & input** to Facet behind the gear in the launcher. The crystal helpers, the crosshair and everything else work the same either way.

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

**Does it cost FPS or add input lag?** With the menu closed and no display module on, Facet skips its overlay frame entirely. The log shows Facet's share of each frame once a minute; it is usually well under a tenth of a millisecond.

**A module is grey and says "Not available".** A Minecraft update moved something Facet needs. The log names what is missing, and the next Facet update brings the module back.

**Something doesn't work.** [Report it](https://github.com/Lizziies/Facet/issues/new/choose) with your Facet and Minecraft version and the lines of `latest.log` around the problem.

## Files

Facet keeps everything in `%LOCALAPPDATA%\Facet`.

- `latest.log` records the current game session and helps with troubleshooting. `previous.log` holds the previous session.
- `loader.log` records launcher and updater activity. `loader.previous.log` holds the previous launcher log.
- `bin` holds the `Facet.dll` extracted from the launcher. Old versions are cleared on the next launch.
- `config.json` stores enabled modules, their keys and their settings.
- `profiles.json` holds your saved profiles.
- `video.ini` stores your VSync and improved input response choice.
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

It is built with [Dear ImGui](https://github.com/ocornut/imgui), [MinHook](https://github.com/TsudaKageyu/minhook), [nlohmann/json](https://github.com/nlohmann/json), [miniz](https://github.com/richgel999/miniz) and [stb_image](https://github.com/nothings/stb). The menu uses Bricolage Grotesque, Instrument Serif and JetBrains Mono under the SIL Open Font License.
