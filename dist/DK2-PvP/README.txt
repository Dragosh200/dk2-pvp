Door Kickers 2 - PvP (test)
===========================

What it does: in co-op, for 2 to 4 players, each player or each team becomes a separate side. You see
opposing troops only while your side can see them, you can shoot each other, and the mission ends
when one side is left. Alone, you can play against a bot.

Requirements
- The same version of Door Kickers 2 on every PC: 1.16, the update of 23 December 2026.
  On any other version the mod does not turn on and says so in dk2pvp.log.
- Every player starts the game with the loader (the host and those who join).
- No game file is changed; the mod stays in memory only until you close the game.

Steps (each player)
1. Install: run DK2-PvP-Setup.exe. It puts the mod in %LOCALAPPDATA%\DK2-PvP and a
   "Door Kickers 2 PvP" shortcut on the desktop. To remove the mod, delete both.
   Without installing: extract the whole DK2-PvP.zip anywhere and use loader.exe from it.
   Windows may say "unrecognized app", because the program is not signed: More info, Run anyway.
2. Double-click the shortcut (or loader.exe). It starts the game through Steam and turns the mod on
   (if the game is already running, it only turns the mod on). It should say "Mod active".
   If something goes wrong, a window shows the error.
   New versions are installed automatically at start (from GitHub); dk2pvp.ini is not changed.
3. The host creates a PRIVATE / friends-only co-op game and invites the other players.
4. Pick a normal mission (not a campaign one). Each player gets their own start area;
   the deploy slots of the others are blocked. On maps with one small deploy area
   the start areas are next to each other, unless the host moves them.
5. The host sets up the match in the PVP SETUP panel, on the left of the deploy screen, before anybody
   is ready. DONE closes the panel, the PVP SETUP button at the bottom opens it again.
   MODE
   - FREE FOR ALL - every player is a side.
   - TEAM VS TEAM - two teams. For every player the host presses TEAM A or TEAM B. Teammates share
     what they see and their plans, and win together. 2 vs 2, 2 vs 1 and 3 vs 1 are all possible.
   - TERRORISTS - the player marked TERRORIST commands all the enemies of the map. That player
     deploys nothing and just presses Ready; the others attack.
   - CO-OP - the game's normal co-op, for 2 to 4 players: everybody together against the
     enemies of the map. Each player brings a squad and commands only that squad; you see each
     other's troops, vision and plans. Anyone with living troops can pause, and the mission goes on
     when all who paused have resumed.
   START AREAS (while the panel is open, every area has a label on the map in the colour of its side)
   - Drag a label: the area moves there. It stays on ground a troop can walk to, never in a wall.
   - Click a label: the area goes to the next player or team, after the last one to nobody. Every side
     always keeps at least one area.
   - RESET AREAS puts everything back where the map has it.
   Only the host sees all the areas; the others see only their own. The mode and the teams are also
   written in the chat for the other players.
6. Alone: host a private co-op game and start without inviting anybody. A bot plays the other side.
   - TERRORISTS, with you as TERRORIST - you command the enemies of the map. The troops you
     deploy go to the bot, which attacks with them.
   - TERRORISTS, with the BOT as TERRORIST - the bot commands the enemies and you attack.
   - FREE FOR ALL, OPPONENT: BOT - the bot gets a copy of your squad. NONE turns it off.
   The bot sees and hears only what its own troops do, and it has the same accuracy, health and speed
   as any troop. It learns from its matches; to reset it, delete dk2bot.txt next to dk2pvp.dll.
   If somebody joins during a match, the bot stops.
7. After the start, the host's dk2pvp.log should say "PVP ON" ("NPC MODE ON" or "CO-OP ON" in the other modes).

For normal co-op the mod can stay on: the host picks CO-OP in the panel. Campaigns are not playable in co-op (a limit of the game).

After a test: send dk2pvp.log from every PC. It is rewritten at every start, so copy it first.

What to expect
- This is a test version: FREE FOR ALL and TEAM VS TEAM have been tried alone with pretended players,
  but not yet in a match on several PCs. The panel and moving the start areas are new and untested.
- A map has a fixed number of start places; with fewer places than sides everybody may use all of them.
- In TERRORISTS several attackers are still enemies of each other.
- The bot is new. It has been tried in TERRORISTS, but not yet in FREE FOR ALL.
- There is no time limit: the match ends when one side is left.
- In FREE FOR ALL and TEAM VS TEAM, the sniper support aims only at the map's enemies, not at other players.
- Separate end screens: the winner sees MISSION COMPLETED, the others MISSION LOST.
- You do not see an opponent's planned paths, and you hear their shots from the fog only roughly.
- When the mod starts, dk2pvp.log should begin with "READY 47 hooks" on every PC.
