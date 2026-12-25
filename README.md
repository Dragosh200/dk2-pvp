<p align="center">
  <a href="https://dragosh200.github.io/dk2-pvp/"><img src="docs/img/banner.jpg" alt="DK2 PvP: a house split between a blue squad and an orange squad"></a>
</p>

<h1 align="center">Door Kickers 2, player versus player</h1>

<p align="center">Your squad against a friend's or a bot's, on the game's own missions.<br>You only see the opponents your troops can see. Last side standing wins.</p>

<p align="center">
  <a href="https://github.com/Dragosh200/dk2-pvp/releases/latest/download/DK2-PvP-Setup.exe"><img src="docs/img/button-download.png" height="54" alt="Download for Windows"></a>
  &nbsp;
  <a href="https://discord.gg/X4han8y8YN"><img src="docs/img/button-discord.png" height="54" alt="Join the Discord"></a>
</p>

<p align="center"><a href="https://dragosh200.github.io/dk2-pvp/"><b>Website with an interactive demo</b></a></p>

Free, unofficial and still an early test version. Reports from full matches between several PCs help the most.

## Modes

The host sets up the match in a panel on the deploy screen: the mode, who is in which team, and where everybody starts. Start areas can be dragged across the map, or clicked to give them to the next player or team. The panel is new in v0.4.0 and has not been tried in a full match yet.

| Free for all or Team vs Team | Terrorists | Co-op |
| --- | --- | --- |
| ![A blue squad and an orange squad in the same house](docs/img/mode-team.webp) | ![Enemies in every room, blue troops at the entrances](docs/img/mode-terrorists.webp) | ![Three squads clearing the same house](docs/img/mode-coop.webp) |
| Every squad is its own side, or the host chooses two teams that share vision and plans. The match ends when one side is left. Alone, you play against a bot. | One player commands every enemy on the map. The others attack. Alone, a bot takes either side. | 2 to 4 players against the map's enemies, each commanding their own squad. |

## Install

1. Run `DK2-PvP-Setup.exe` and choose **Yes**. It puts a **Door Kickers 2 PvP** shortcut on your desktop.
2. Start the game from that shortcut. It opens the game through Steam and turns the mod on.
3. Host a private or friends-only co-op game, invite up to three players and play a normal mission. Playing alone? Start without inviting anybody and a bot takes the other side.

Every player needs the mod and the same version of Door Kickers 2: **1.16, with the update of 23 December 2026**.

### "Windows protected your PC"

The program is new and not digitally signed, so Windows does not recognize it. If you downloaded it from this page and want to run it, choose **More info**, then **Run anyway**. You should only have to do this once. Do not turn off your antivirus for it.

### Good to know

- This is a native code mod: it runs with the same rights as the game. Only install it if you trust this page.
- It does not run in the game's sandbox (`DoorKickers2_sandbox.exe`).
- No game file is changed: the mod is loaded into the running game's memory.
- At start, the loader checks this page for a new version and installs it if its signature is valid. Your settings in `dk2pvp.ini` are kept.
- To play without the mod, start the game from Steam as usual.
- To remove it, delete the desktop shortcut and the folder `%LOCALAPPDATA%\DK2-PvP`.
- Prefer not to install? Extract the whole [zip](https://github.com/Dragosh200/dk2-pvp/releases/latest/download/DK2-PvP.zip) and run `loader.exe` from it.

## Source code

The complete source of the mod, the loader and the installer is in this repository, under the [MIT License](LICENSE). [BUILDING.md](BUILDING.md) explains how to build it; v0.4.0 built from here is identical to the published files.

## Made entirely with Claude

Everything here was made with [Claude](https://claude.com), Anthropic's AI: the mod, the installer and the website. I don't take any credit for it. I'm just happy that it turned out to be possible.

---

Not affiliated with or endorsed by the developers of Door Kickers 2 or Anthropic. Game artwork belongs to its owners.
