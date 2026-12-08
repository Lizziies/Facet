<p align="center">
  <img src="assets/logo.svg" alt="FACET" width="380">
</p>

# Facet

Facet ist ein kleiner Crystal-PvP-Zusatz für Minecraft Bedrock (Windows). Er läuft neben OderSo und kümmert sich vor allem um Crystal-Kram, den OderSo nicht hat. Er nimmt keine von OderSos Tasten und doppelt nur ein Modul mit Absicht: das Fadenkreuz.

Alles ist legit: kein Auto-Totem, kein Auto-Crystal, kein Autoklicker, keine Reach. Facet schickt nichts an den Server, was das normale Spiel nicht auch schicken würde.

## Module

**Crystal Optimizer**: Wenn du einen Crystal schlägst, verschwindet er bei dir sofort, statt erst nach der Antwort vom Server. Dein nächster Rechtsklick trifft dann direkt den freien Obsidian, und du crystallst um deinen Ping schneller. Entfernt der Server den Crystal doch nicht, kommt er nach der eingestellten Wartezeit zurück (Standard 400 ms, etwas mehr als dein Ping ist gut).

**Crystal CPS**: Eine kleine Anzeige mit deinen Crystals pro Sekunde, deinem Bestwert und der Summe. Gut zum Üben. Wie alle Anzeigen kannst du sie über „Verschieben“ auf der Modulseite frei platzieren und durchsichtiger machen.

**Anchor Charge**: Schaust du auf einen Anker, zeigt eine kleine Leiste unter dem Fadenkreuz, wie weit er geladen ist (0 bis 4 Glowstone). Größe und Abstand stellst du im Menü ein, dort läuft auch eine Vorschau.

**Item Highlight**: Totems leuchten in jedem Slot, also in Hotbar, Inventar, Offhand und Kisten. Auf Wunsch auch Crystals, Anker, Glowstone und Obsidian, jedes in seiner Farbe.

**Custom Crosshair**: Dein eigenes Fadenkreuz statt dem vom Spiel, mit allem aus dem Monchi-Fadenkreuz: Kreuz, Punkt, Kreis, Kreuz mit Punkt, T, Herz, Quadrat, Raute, Dreieck, eigene Pixel-Art aus dem Editor oder ein PNG aus dem Ordner `crosshairs`. Dazu Rand in jeder Farbe, Regenbogen, Farbe und Pulsieren beim Klicken, Aufweiten beim Laufen und Springen, Drehung und Dauerdrehung, Versatz. Auf Wunsch färbt es sich um, solange ein Spieler oder Mob in Schlagreichweite drunter ist, oder es kehrt die Farben darunter um wie das normale. Es taucht nur auf, wenn das Spiel selbst eins zeigen würde, und genau an derselben Stelle. Das Fadenkreuz von OderSo schaltest du dafür aus.

**Pop Animation**: Die Animation, wenn dein Totem auslöst, kleiner, kürzer, verschoben oder ganz weg.

Achtung: Manche Server zählen Crystal-Optimierer als Vorteil. Schau in die Regeln, bevor du ihn dort anmachst.

## Benutzen

1. OderSo starten wie immer.
2. Minecraft starten.
3. `FacetLoader.exe` starten. `Facet.dll` muss im selben Ordner liegen. Der Loader wartet auf das Spiel und auf OderSo und lädt Facet danach.

Im Spiel öffnet **Rechts-Shift** das Menü (die Taste kannst du unter „Info & Taste“ ändern). **Strg+Ende** entlädt Facet wieder.

Facet startet auf Englisch und spricht auch Deutsch; umstellen kannst du das unter „Info & Taste“ oder im Loader über das Zahnrad.

Alles, was Facet speichert, liegt in `%LOCALAPPDATA%\Facet`:

- `latest.log`: das Log der aktuellen Spielrunde (`previous.log` ist die davor). Das hilft, wenn was nicht geht.
- `loader.log`: das Log des Loaders und Updaters (`loader.previous.log` ist die davor).
- `config.json`: welche Module an sind und ihre Einstellungen.
- `crosshairs`: deine gespeicherten Fadenkreuze als PNG. Eigene Bilder bis 64 Pixel kannst du einfach dazulegen.
- `sigs.json` (optional): ersetzt die eingebauten Signaturen, siehe unten.

## Updates

Beim Start fragt `FacetLoader.exe` per HTTPS die neueste Version aus den GitHub Releases von `Lizziies/Facet` ab. Ist eine neue Version da, erscheint ein kleiner Hinweis mit **Update** und **Später**.

- Beide Dateien (`Facet.dll` und `FacetLoader.exe`) werden nur über HTTPS aus diesem Repo in einen temporären Staging-Ordner geladen und vor dem Tausch gegen `SHA256SUMS.txt` geprüft.
- Ist `Facet.dll` gerade in Minecraft geladen, tauscht der Loader noch nichts und pausiert Auto-Inject. Sobald du im Spiel **Strg+Ende** drückst oder Minecraft schließt, werden DLL und EXE gemeinsam ersetzt und der Loader startet neu.
- Bei Fehlern bleibt die alte Version unverändert erhalten und der Grund steht in `loader.log`.

## Herunterladen & Bauen

Fertige Builds (`Facet.dll`, `FacetLoader.exe` und `SHA256SUMS.txt`) findest du unter **Releases** – sie werden automatisch auf GitHub Actions (`windows-latest`) gebaut.

Selbst bauen unter Windows mit Visual Studio 2022:

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Danach liegen beide Dateien in `build\Release`.

## Lizenz

GPL-3.0, siehe `LICENSE`.

## Neue Minecraft-Version

Die Signaturen stehen in `sigs/sigs.json`, ein Eintrag pro Minecraft-Version. Facet liest die Version aus der Spieldatei. Gibt es für genau diese Version keinen Eintrag, nimmt es den nächstälteren. Kleine Updates brauchen deshalb oft gar nichts.

Wenn nach einem Update ein Modul grau ist („Nicht verfügbar“), steht im Log, welche Signatur fehlt. Dann sucht man das Muster in der neuen Spieldatei, trägt die neue Version mit Muster und Offsets in `sigs/sigs.json` ein und baut neu. Zum schnellen Testen ohne Neubauen kannst du die geänderte `sigs.json` auch nach `%LOCALAPPDATA%\Facet` legen, die hat dann Vorrang vor der eingebauten.
