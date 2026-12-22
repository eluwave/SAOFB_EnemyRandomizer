EnemyRandomizer 0.7.29 for Sword Art Online: Fatal Bullet

Installation
Back up your save and close the game. Tested with Fatal Bullet 1.9
on Win64 and UE4SS 4.0.0 Experimental ba9c125. Enable the BeginPlay
and EngineTick hooks in UE4SS.
Extract the mod ZIP into SAOFB/Binaries/Win64/ue4ss/Mods.
Check for EnemyRandomizer/dlls/main.dll and EnemyRandomizer/enabled.txt.
To uninstall, close the game and remove the EnemyRandomizer folder.

How it works
Enemies and bosses from other areas load gradually as you play.
Recent families have lower odds. Empty spawn points can roll again
once their previous occupants despawn. Early encounters can stay
vanilla and some groups can repeat.
The area keeps its level range and difficulty settings. Normal, UFG
and part-break drops come from the replacement, even for empty tables.

Limitations
Some scripted encounters and incompatible AI or equipment setups
are skipped. Armed slots can also roll unarmed enemies. Facsimile
slots can do the same on the supported 1.9 executable.
Large enemies can get stuck. Enemies may float above the terrain.
Quest progression and map-specific rewards can be affected.

Offline play is recommended. The experimental co-op code allows the
host to change encounters for everyone. Joining clients skip local
rolls. Known co-op defeat targets are reserved by map, but other
objectives can still break. Avoid public matchmaking. Check the game
licence and anti-cheat rules before use.

Building from source
Use Git, Visual Studio with MSVC x64 tools, and RE-UE4SS at ba9c125
with submodules initialized, generated headers and the matching DLL.
From the repository root in PowerShell, run
.\build.ps1 -Ue4ssSource 'C:\RE-UE4SS' -Ue4ssDll 'C:\path\to\UE4SS.dll'

The script fetches build dependencies, runs tests and packages
dist/EnemyRandomizer.zip. Add -TraceButcher for the playtested
diagnostic variant in dist/diagnostic/EnemyRandomizer.zip.
That variant includes Bloody Butcher, extra AI logging and recovery
attempts for stalled enemies. See TRACE.txt in the diagnostic ZIP.
