# Changelog

What changed in each Facet release, newest first. The launcher updates itself, and after an update Facet shows the
notes of the new version under **Info & Key** in game.

## 0.4.1 (2026-12-23)

- Fixed: the Ping display stayed empty on servers. Since Minecraft 26.60 the game reaches them over a new kind of connection that Facet did not read. Ping now times the checks the game makes there itself, and still sends nothing.
- Ping's graph now shows the last two minutes. The choice of how it is measured is gone, because the new connection has only one way.

## 0.4.0 (2026-12-23)

Facet started as an add-on with 10 modules. With 0.4.0 it is a full client with 46, in a new menu, and it also runs without another client.

- New menu: every category has its own panel. Under **Look** you pick the accent colour, how see-through the panels are and the animations, and the launcher follows them. Over a bright world the panels let less of the game through, so the text stays readable.
- The card after loading and the cards in the corner now look like the menu.
- The first time you open the menu, a short tour shows you around and says what every module does. Info & Key starts it again.
- Profiles: keep your setup under names of your own and switch between them in one click, keys included. Copy code turns your setup into a short code a friend can paste; before it loads you see what it changes, and Undo takes it back.
- The launcher asks for your main client (OderSo, Flarial or none) and waits for it before it loads Facet. Camera and input stay with the main client unless you give them to Facet.
- The launcher loads Facet only once Minecraft has reached its main menu and every other client in it has finished loading, so a client that takes long no longer crashes the game.
- The launcher can switch between every Minecraft version Facet supports. It gets the official package from Microsoft, and before an older version starts it backs up your worlds.
- Works on Minecraft 26.65, 26.70 and 26.71, Server Lag Fix, Smooth FOV, the VSync and input response switches and the new modules included. On 26.65 FreeLook, Hurt Color and Glint Color are not available.
- Every module can have its own key. Pick it at the top of the module's settings, then press it while you play to turn the module on or off. A small card in the corner shows which way it went.
- New Module List: shows which Facet modules are on, in a corner of your choice, with the Facet wordmark on top.
- New Item Counter: how many crystals, anchors, glowstone, obsidian, pearls, apples and XP bottles you still carry, with a warning when one runs low.
- New FPS display: frames per second, and if you like the frame time, your 1 % lows and a graph in which every stutter stands out.
- New CPS display: clicks per second, left and right, with your best this session.
- New Ping display: your round trip to the server, with jitter, packet loss and a graph if you like, read from the game's own traffic, so it sends nothing.
- New Fight Stats: a card after every fight with its length, your hits, crystal hits, your pops and your opponents', top CPS and ping, and the items it took. Your bests and the last 20 fights stay after the game closes.
- New Pop Sound: a sound of your choice when a totem pops, one for yours and one for other players', each one of Facet's 18 or your own .wav, .mp3 or .ogg with its own volume, pitch and variation.
- New Minimal View Bobbing: the world stays still while you walk, your hand still bobs.
- Minimal View Bobbing can also keep the camera level when you take a hit and hold the field of view steady while sprinting or drawing a bow.
- Facet now also speaks Spanish, French, Italian, Portuguese, Dutch, Polish, Turkish, Russian and Ukrainian, and on Automatic it picks the language of your Minecraft, or else of Windows.
- New Kill Effects: when a player you fought dies, a marker on your crosshair, a flash along the edges, crystal shards, rings or hearts, your streak and a sound of your choice that climbs with the streak.
- Custom Crosshair: 23 shapes, new ones like star, sparkle, flower, crystal, moon, bow, scope and brackets, all drawn sharp and exactly in the middle. Outline, glow, a centre dot, outer lines, colours of your own and ready-made styles.
- FPS, CPS and Ping: put the number left, in the middle or right of its box and the name before, after, above or below it, like a cell in a spreadsheet.
- Every colour row has a colour of your own, the menu's accent included: pick it in a colour field with a hue bar or type its hex code.
- Facet now also works as a full client on its own: with no other client in the game, C zooms and every module is yours. Next to OderSo or Flarial it notices them and leaves their keys and modules alone.
- New in Combat: Hitbox, Hurt Color, Bow Sensitivity, Block Hit and Null Movement, which starts off because some servers count it as an advantage.
- New in Visual: FOV Changer, Zoom, Fullbright, Fire Height, View Model, Block Outline, Glint Color and Nametag, plus Motion Blur and Saturation, which cost a little performance and start off.
- New in Visual: FreeLook (hold F to look around while your player keeps facing ahead), Snaplook (hold V to see yourself from the front) and Item Physics, which lays dropped items flat on the ground.
- New Dynamic Lights: a torch, lantern or another light in your hand lights up the blocks around you like a placed one, and the light walks with you. Only on your screen; it can cost a little performance and starts off.
- New in HUD: Keystrokes, a Chat with timestamps, stacked repeats, search and copy, ArmorHUD, Durability Warning and Inventory HUD.
- New in Utility: MC GUI Scale, Display Changer and Faster Inventory. Clutch Lock is now Inventory Lock and can also hold back Q and the number keys in open inventories.
- New HUD editor: drag every display where you want it, pull a corner or scroll to resize it, and let it line up with the middle of the screen, the edges and the other displays. Arrow keys, a grid and undo are there too. A size slider in the menu shows the display at its real spot while you drag it.
- Every module has Reset all at the top of its settings, which puts them back to their defaults. Undo brings them back.
- Displays such as FPS or Keystrokes now go away the moment you press Esc or open the inventory, and come back the moment you play on. Hide delay lets each of them wait up to a second instead.
- The menu closes when you switch to another window, and it always opens with its panels alone, without the module page you left open.
- Fixed: when Minecraft ran in a window smaller than 1920x1080, a maximized one included, the menu had no mouse cursor. Now it has one in every window size.
- Fixed since the beta: FreeLook turns the camera with your mouse, and MC GUI Scale works at once in the running game.
- Fixed since the beta: dropped items with Item Physics lie inside their hitbox, and Hitbox's look line points where a mob really looks.
- Fixed since the beta: the FPS number is right straight after the inventory or a pause, and Kill Effects no longer plays a kill late.
- Fixed since the beta: Zoom, FreeLook and Snaplook notice when OderSo or Flarial joins while you play, and every key picker refuses a key that is already taken.
- Fixed since the beta: long chat messages wrap, displays at the edge stay on the screen, and a module that fails no longer takes others down with it.
- After an update, Facet tells you what's new on the Info page, which now also links to the website and the bug report form.
- While you play, the launcher draws only one frame a second.
- Beta updates: the launcher now takes new betas on its own (Beta updates, on by default in its settings). Turned off, you stay on the regular releases and each new beta is offered once.
- Anonymous count: once a day, after Facet has loaded into the game, the launcher sends a random number made on your PC and its version, to show how many people play Facet. Nothing else: no name, no IP address, nothing about Windows. Turning it off at the bottom of the launcher's settings deletes the number.
- Loading Facet into the game pauses it only once, for a moment, and Instant Switch and Hitbox cost far less per frame.
- The log stays free of warnings when Facet runs next to another client.

## 0.3.12 (2026-12-14)

- New switches for VSync and improved input response, in the launcher and on the Info page. With VSync off and improved input response on, Minecraft keeps its VSync setting and Facet sends every frame without sync, so you get both.
- Both switches apply in the running game, in the order the game needs.
- The Info page shows whether the game really uses improved input response.
- The overlay starts faster.

## 0.3.11 (2026-12-13)

- Clutch Lock refills ender pearls into the hotbar like crystals.

## 0.3.10 (2026-12-13)

- Totem Lock became Clutch Lock: while a screen shows totems, only Shift+click moves items. The offhand totem comes first, then crystals, anchors, glowstone and obsidian refill into the hotbar and keep their place.
- New Smooth FOV: eases the field of view change when you start or stop sprinting.
- The Pop Animation preview sits above its sliders and plays while you drag one.

## 0.3.9 (2026-12-12)

- New Server Lag Fix: fewer frame drops on servers whose resource pack builds a heavy chat or HUD. You can also hide the server's popup texts above the hotbar.
- New Settings Guard: when a Minecraft bug resets your settings and pack list on start, Facet puts your copy back.
- New Totem Lock: in inventory screens, a plain click on a totem needs Shift.

## 0.3.8 (2026-12-12)

- Removed Crystal CPS, Totem Tracker and Totem Warning to keep Facet focused on what helps in a crystal fight.

## 0.3.7 (2026-12-12)

- Far fewer page faults on servers with a heavy UI: Facet lets the game's memory allocator keep freed memory for a minute instead of handing it back right away.

Older versions are on the [releases page](https://github.com/Lizziies/Facet/releases).
