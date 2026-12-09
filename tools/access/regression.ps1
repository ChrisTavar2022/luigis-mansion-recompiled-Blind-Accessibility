# Accessibility regression suite: silent runs of features already built, each checked against what
# it said or logged when it last worked. Run before every build is handed to the user.
#   powershell -ExecutionPolicy Bypass -File tools/access/regression.ps1 -App <installed APPDATA folder> -Save <card folder> -Out <dir>
# -App: an APPDATA folder holding "Luigi's Mansion Recompiled" with install.ini, the built game module and
#       warm shader caches (each run gets its own copy: runs sharing one lock dawn_cache.db and stall).
# -Save: a memory card folder (LM_CARD_DIR) with a file up to Area 2 or later, for the save-based runs.
# -Only: comma-separated scenario names. -Parallel: runs at once (default 4). -CheckOnly: re-check the last logs.
param(
    [Parameter(Mandatory)][string]$App,
    [Parameter(Mandatory)][string]$Save,
    [Parameter(Mandatory)][string]$Out,
    [string]$Only = "",
    [int]$Parallel = 4,
    [switch]$CheckOnly  # only re-check the logs already in -Out
)
$ErrorActionPreference = "Stop"
$exe = Join-Path $PSScriptRoot "..\..\build\windows-clang\LuigisMansionRecomp.exe" | Resolve-Path
New-Item -ItemType Directory -Force $Out | Out-Null
$saveKeys = "600:START*10,1000:A*6,1800:A,2000:A*3,2600:A*3"
# Slim: hold the vacuum (R) 800 frames, then throw (L), over and over.
$slimKeys = $saveKeys; for ($f = 4000; $f -lt 30000; $f += 900) { $slimKeys += ",${f}:R*800,$($f + 800):L*10" }
# Mr. Luggs: the vacuum held in bursts while the nozzle swings about his table.
# Nana: after both door walks, A taps at the basket (tips the yarn out), then vacuum bursts with a throw (L) after each.
$nanaKeys = $saveKeys
for ($f = 13000; $f -lt 19000; $f += 250) { $nanaKeys += ",${f}:A" }
for ($f = 19000; $f -lt 34000; $f += 900) { $nanaKeys += ",${f}:R*700,$($f + 700):L*10" }
$luggsHoldKeys = $saveKeys; for ($f = 4900; $f -lt 20000; $f += 400) { $luggsHoldKeys += ",${f}:R*360" }
$luggsKeys = $saveKeys; for ($f = 4600; $f -lt 20000; $f += 700) { $luggsKeys += ",${f}:R*600,$($f + 150):CLEFT*25,$($f + 350):CRIGHT*50,$($f + 500):STICKLEFT*15" }

# name, seconds, keys, use save, environment ("A=B|C=D"), checks: @(log, regex, min count, what it shows)
# log is "say" (the announcement log) or "out" (stdout).
$scenarios = @(
    # The start also probes Prism (it chooses an output and logs it, saying nothing): any choice passes,
    # the screen reader on a PC with one running (NVDA here, 2026-12-01).
    @{ n = "start"; q = 90; k = "600:START*10,1000:A*6"; s = $false; e = "LM_ACCESS_PRISM_PROBE=1"
       c = @(@("out", "\[access\] Prism [0-9.]+ chose ", 1, "Prism loads and chooses an output"),
             @("say", "Press Start", 1, "title screen spoken"), @("say", "Which file would you like", 1, "file screen spoken"),
             @("say", "^\+ Foyer", 1, "room name on arrival")) },
    @{ n = "hunt"; q = 170; k = "600:START*10,1000:A*6"; s = $false
       e = "LM_SKIP_TEST=3000:pos:0,550,-3300|LM_GHOST_HUNT=9|LM_GHOST_HUNT_BEAM=89|LM_GHOST_HUNT_DMAX=300|LM_GHOST_HUNT_R=0|LM_GHOST_LIGHTS=1|LM_ACCESS_FEEL_LOG=1|LM_VIRTUAL_PAD=40:attach=ps"
       c = @(@("out", "ghost hooked: type \d+, vibration ok", 1, "hook buzz reaches the pad"), @("say", "caught", 1, "catch spoken"),
             @("say", "stunned", 1, "stun spoken"), @("out", "\[feel\] \d at", 1, "vibration guide running"),
             @("say", ", 100 percent", 1, "ghost health on the vacuum"), @("say", "^25 percent", 1, "health falls by quarters")) },
    @{ n = "doors"; q = 300; k = "600:START*10,1000:A*6"; s = $false; e = "LM_PATCHES=41,42|LM_ACCESS_TEST_WALK=1400:1"
       c = @(@("say", "Through the door", 2, "Go to door walks go through"), @("say", "^\+ Fortune-teller's Room", 1, "room behind the door reached"),
             @("say", "did not open", 0, "no failed door (must be 0)")) },
    # The vibration guide on door walks in a real save (no key patch: patches 41/42 open doors the game
    # still counts as locked, so they would feel locked).
    @{ n = "feel"; q = 200; k = $saveKeys; s = $true; e = "LM_ACCESS_TEST_WALK=3300:1|LM_ACCESS_FEEL_LOG=1|LM_VIRTUAL_PAD=40:attach=ps"
       c = @(@("say", "Through the door", 1, "door walk from the save"), @("out", "\[feel\] 3 at", 1, "doorway pulse on the way"),
             @("out", "\[feel\] [12] at", 1, "wall or furniture felt on the way"),
             @("say", "Fortune-teller.s Room is locked", 1, "the game refuses the locked door"), @("out", "\[feel\] 4 at", 1, "locked pulse once refused"),
             @("out", "\[feel\] wall change", 1, "double tap at a corner or wall end")) },
    # Scanner (the white cane until 2026-12-01; it starts 500 frames after the opening scene, whose end
    # can come just before it: the game is held while it runs, so the room's doors were not listed yet).
    # Hold the left shoulder in the Foyer, sweep the right stick (raw axes, +y down), rest, let go;
    # then a quick tap, which repeats the hint.
    @{ n = "cane"; q = 260; k = "600:START*10,1000:A*6"; s = $false
       e = "LM_ACCESS_WORLD_LOG=1|LM_RUMBLE_LOG=1|LM_CANE_DT=0.0016|LM_VIRTUAL_PAD=40:attach=ps,3100:leftshoulder=1,3700:rightx=1,3840:rightx=0,4400:righty=-1,5600:righty=0,5650:rightx=-1,6100:rightx=0,6150:lefty=-1,6160:lefty=0,6180:leftx=1,6190:leftx=0,6250:righty=1,6450:righty=0,6800:leftshoulder=0,7100:leftshoulder=1,7104:leftshoulder=0"
       c = @(@("say", "^Scanner$", 1, "holding the left shoulder starts the scanner"), @("out", "cane on at", 1, "scanner started in play"),
             @("out", "cane bumps a wall", 1, "a wall bump thumps"), @("out", "cane on another tile of", 1, "the same thing on another tile is said again"),
             @("out", "cane touches", 1, "something in the room read"), @("say", "^Hallway door$", 1, "a door in the wall is found"), @("out", "cane rests at", 1, "where in the room, on a rest"),
             @("out", "cane off \(left shoulder let go\)", 1, "letting go ends it"),
             @("out", "cane flick North: ", 1, "a flick north names landmarks"), @("out", "cane flick East", 1, "a flick east"),
             @("out", "\[rumble\] accessibility", 1, "wall edge felt by vibration"),
             @("out", "cane edge turns", 1, "corner of the back wall: knock and double tap"),
             @("say", "^Poster, \d+ by \d+ tiles?$", 1, "furniture found, with its size in tiles")) },
    @{ n = "key"; q = 160; k = "600:START*10,1000:A*6"; s = $false; e = "LM_SKIP_TEST=2300:flag:3|LM_ACCESS_TEST_WALK=2600:4"
       c = @(,@("out", "key -?\d+ taken", 1, "Go to walk picks up the key")) },
    @{ n = "slim"; q = 480; k = $slimKeys; s = $true; e = "LM_SKIP_TEST=3300:pos:-1000,150,-3500|LM_ACCESS_WORLD_LOG=1"
       # Whether the bot's fixed rhythm vacuums him during a stun is luck (3, 1 and 0 hooks in three runs):
       # the steady parts are checked here, health on the vacuum in the hunt.
       c = @(@("say", "Slim Bankshot stunned|Slim Bankshot's heart shows", 1, "Slim's stun spoken"), @("say", "Got it. Left trigger throws at Slim Bankshot", 1, "ball lock and throw target")) },
    # Mr. Luggs (2026-12-01): candles lit by the test aid, the food lock, the vacuum swung about. Lit candles
    # stay lit (159 flames blown out in the same run without it, 0 with it), and his harmless shoves are absorbed.
    @{ n = "luggs"; q = 400; k = $luggsKeys; s = $true
       e = "LM_SKIP_TEST=3300:pos:-375,0,-1900|LM_TEST_STATE=poltergust+fire|LM_ACCESS_TEST_LIGHT=25|LM_ACCESS_TEST_WALK=4300:0|LM_ACCESS_TEST_WALK_NAME=Mr. Luggs' food|LM_SETTINGS_AT=100:accessibility.no_hazard_damage=1"
       c = @(@("say", "Mr. Luggs is waiting for his dinner", 1, "his fight's first step spoken"), @("say", "Locked on Mr. Luggs' food", 1, "the food lock"),
             @("out", "a lit candle kept from going out", 1, "Lit candles stay lit: the vacuum's snuffing undone"),
             @("out", "flame went out.*vacuum on", 0, "no flame blown out by the vacuum (must be 0)"),
             @("out", "hit from type 44, damage 0, kind 3, absorbed", 1, "his harmless shove absorbed, no knock back")) },
    # Mr. Luggs through to the end: candles lit by the test aid, the hunt aid catching only his waiters (type 56), stunned as the flashlight would.
    @{ n = "luggsfight"; q = 700; k = $luggsKeys; s = $true
       e = "LM_SKIP_TEST=3300:pos:-375,0,-1900|LM_TEST_STATE=poltergust+fire|LM_ACCESS_TEST_LIGHT=25|LM_ACCESS_TEST_WALK=4300:0|LM_ACCESS_TEST_WALK_NAME=Mr. Luggs' food|LM_SETTINGS_AT=100:accessibility.no_hazard_damage=1|LM_BOSS_LOG=1|LM_GHOST_LIGHTS=1|LM_GHOST_HUNT=3|LM_GHOST_HUNT_TYPES=56|LM_GHOST_HUNT_BEAM=23|LM_GHOST_HUNT_DMAX=600|LM_GHOST_HUNT_R=0|LM_ACCESS_TEST_DODGE=1|LM_ACCESS_TEST_LUGGS_ANGRY=60"
       c = @(@("say", "Mr. Luggs is waiting for his dinner", 1, "his fight's first step spoken"), @("say", "^Fireball, go ", 5, "a dodge side said for each fireball"),
             @("say", "He is tired and his heart shows, [0-9]+ tiles? ", 1, "tired after a dodged volley, with where he is")) },
    # His capture is not checked: the test aid stuns him only now and then (2 of 12 runs caught him, 2026-12-02).
    # His anger the game's own way (2026-12-02, the user's fight never started): the vacuum held on his
    # plate drains its servings (3, counted by fn_8014BFB0) past the point it looks empty; no test aid.
    # Bot-dependent (2026-12-04): passes in some runs and not others with the same build (older runs too).
    # Failures come from the lock's left-stick turn fallback walking Luigi off the table (world log: "trying
    # the left stick") and from his waiters bringing more food first. One walk only (LM_ACCESS_TEST_WALK_MAX).
    @{ n = "luggsfood"; q = 500; k = $luggsHoldKeys; s = $true
       e = "LM_SKIP_TEST=3300:pos:-375,0,-1900|LM_TEST_STATE=poltergust+fire|LM_ACCESS_TEST_LIGHT=25|LM_ACCESS_TEST_WALK=4300:0|LM_ACCESS_TEST_WALK_NAME=Mr. Luggs' food|LM_ACCESS_TEST_WALK_MAX=1|LM_SETTINGS_AT=100:accessibility.no_hazard_damage=1,accessibility.no_ghost_damage=1|LM_ACCESS_TILT_LOG=1|LM_ACCESS_WORLD_LOG=1"
       c = @(@("say", "Keep the vacuum on his plate, even though it looks empty", 1, "told to keep draining an empty-looking plate"),
             @("out", "Mr. Luggs: servings left 0", 1, "every serving drained"),
             @("say", "A serving gone: two left", 1, "a drained serving said"),
             @("out", "type 44 strategy [0-9A-F]+ state [12] -> 4", 1, "angry the game's own way (state 4)")) },
    # "Fireballs that touch you still count" (2026-12-02): no dodging at all, so fireballs touch Luigi; with
    # the setting off he never tires that way, with it on he does.
    @{ n = "luggskept"; q = 700; k = $luggsKeys; s = $true
       e = "LM_SKIP_TEST=3300:pos:-375,0,-1900|LM_TEST_STATE=poltergust+fire|LM_ACCESS_TEST_LIGHT=25|LM_ACCESS_TEST_WALK=4300:0|LM_ACCESS_TEST_WALK_NAME=Mr. Luggs' food|LM_SETTINGS_AT=100:accessibility.no_hazard_damage=1,accessibility.no_ghost_damage=1,accessibility.no_thrown_damage=1,accessibility.luggs_volley_kept=1|LM_BOSS_LOG=1|LM_GHOST_LIGHTS=1|LM_GHOST_HUNT=3|LM_GHOST_HUNT_TYPES=56|LM_GHOST_HUNT_BEAM=23|LM_GHOST_HUNT_DMAX=600|LM_GHOST_HUNT_R=0|LM_ACCESS_TEST_LUGGS_ANGRY=60"
       c = @(@("say", "Five volleys and he tires, even if some touch you", 1, "his angry line follows the setting"),
             @("out", "fireball touched Luigi, volley kept", 1, "a touching fireball keeps the volley"),
             @("say", "He is tired and his heart shows", 1, "tired without dodging")) },
    # Nana (2026-12-04): Go to a yarn ball (Thrown, category 9), the lock aims the vacuum, the bot holds it
    # and throws once a ball is on the nozzle; her and the yarn's [state] lines show whether throws land
    # and whether balls come back (the user: the yarn "only shows up once").
    # The teleport alone left her fight unstarted (yarn in state D all run, 2026-12-04): Luigi walks out
    # through the Hallway door and back in, to the basket, where A tips the yarn out (2026-12-04), then to a ball.
    @{ n = "nana"; q = 700; k = $nanaKeys; s = $true
       e = "LM_SKIP_TEST=3300:pos:-300,550,-4700|LM_TEST_STATE=poltergust|LM_ACCESS_WORLD_LOG=1|LM_BOSS_LOG=1|LM_ACCESS_TEST_WALK=3900:1|LM_ACCESS_TEST_WALK_SEQ=1/Hallway,1/Nana,14/Yarn basket,9/Yarn|LM_ACCESS_TEST_THROW=60|LM_SETTINGS_AT=100:accessibility.no_hazard_damage=1,accessibility.no_ghost_damage=1,accessibility.no_thrown_damage=1"
       c = @(@("out", "\[menu\] 9: Yarn", 1, "yarn balls in Go to"), @("out", "Nana's yarn spilled", 1, "the vacuum spills the basket"), @("say", "The yarn spilled onto the floor", 1, "the spill said")) },
    @{ n = "goto"; q = 200; k = $saveKeys; s = $true; e = "LM_SKIP_TEST=3300:pos:3500,550,-4600|LM_ACCESS_WORLD_LOG=1|LM_ACCESS_TEST_WALK=3900:15"
       c = @(@("say", "^Here: ", 1, "Go to walks arrive"), @("out", "\[nav\] walking", 1, "route built")) },
    @{ n = "moon"; q = 330; k = "$saveKeys,9000:X,9500:A,9700:A,9900:A,10100:A,10300:A"; s = $true; e = "LM_SKIP_TEST=3300:pos:4300,550,-3300;3500:flag:49|LM_ACCESS_WORLD_LOG=1"
       c = @(@("say", "telescope", 1, "Observatory room hint"), @("say", "meteor is in Go to", 1, "meteor hint")) },
    @{ n = "lock"; q = 200; k = $saveKeys; s = $true; e = "LM_SKIP_TEST=3300:pos:600,550,-4290|LM_ACCESS_WORLD_LOG=1|LM_ACCESS_TEST_WALK=3700:11|LM_ACCESS_TEST_WALK_NAME=Fire|LM_ACCESS_TEST_AIM_HOLD=300"
       c = @(,@("out", "locking on", 1, "Lock on after Go to")) },
    # Every room of the mansion: Luigi put on open floor in each in turn (LM_ACCESS_ROOM_TOUR), with damage off.
    # Baseline 2026-11-27: 67 rooms entered (the upper Washroom and Bathroom and the lower Bathroom
    # read as the room below or next door), 10 with a portrait ghost in Go to; the Secret Altar is skipped.
    @{ n = "tour"; q = 1000; k = "600:START*10,1000:A*6"; s = $false
       e = "LM_ACCESS_ROOM_TOUR=150|LM_SETTINGS_AT=100:accessibility.no_ghost_damage=1,accessibility.no_thrown_damage=1,accessibility.no_hazard_damage=1,accessibility.no_floor_damage=1"
       c = @(@("out", "\[tour\] done", 1, "the tour reached every room"), @("out", "result: in room [0-9]+ \([^)]+\), [0-9]+ things", 66, "rooms entered, named and listed (baseline 67)"),
             @("out", "bosses: ", 10, "portrait ghosts listed in their rooms (baseline 10)")) },
    # Go to routes between every pair of doors in every room (LM_ACCESS_NAV_AUDIT). Baseline 225 of 234.
    @{ n = "routes"; q = 120; k = "600:START*10,1000:A*6"; s = $false; e = "LM_ACCESS_NAV_AUDIT=1"
       c = @(,@("out", "routes tried, [0-9] failed", 1, "no more than 9 routes fail (baseline 9)")) },
    # Boss fights driven by the boss bot (LM_BOSS_DRIVE): Chauncey through his flag 47 scene, Bogmire and
    # Boolossus in their arenas. Bowser is the next scenario.
    @{ n = "chauncey"; q = 330; k = "600:START*10,1000:A*6"; s = $false; e = "LM_START_MAP=2|LM_START_APPEAR=1|LM_SKIP_TEST=2600:flag:47|LM_BOSS_DRIVE=1|LM_ACCESS_TEST_THROW=45"
       c = @(@("say", "Vacuum the rocking horse to wake him", 1, "Nursery hint"), @("say", "Rocking horses are charging", 1, "fight phases spoken"),
             @("say", "Locked on Chauncey", 1, "boss lock"), @("say", "Got it. Left trigger throws at Chauncey", 1, "ball lock and throw target"),
             @("say", "Chauncey, 100 percent", 1, "health on the vacuum")) },
    @{ n = "bogmire"; q = 300; k = "600:START*10,1000:A*6"; s = $false; e = "LM_START_MAP=13|LM_START_APPEAR=1|LM_BOSS_DRIVE=1|LM_ACCESS_TEST_THROW=150"
       c = @(@("say", "Shadow coming", 1, "fight phase spoken"), @("say", "Got it. Left trigger throws at Bogmire", 1, "shadow lock and throw target"),
             @("say", "Locked on Bogmire", 1, "boss lock")) },
    @{ n = "boolossus"; q = 300; k = "600:START*10,1000:A*6"; s = $false; e = "LM_START_MAP=11|LM_START_APPEAR=1|LM_BOSS_DRIVE=1|LM_ACCESS_TEST_THROW=150"
       c = @(@("say", "Pull Boolossus onto the horn of an ice statue", 1, "fight phase spoken"), @("say", "Locked on Boolossus", 1, "boss lock"),
             @("say", "Boolossus has split", 1, "split spoken")) },
    # Bowser: Luigi put in the Secret Altar starts King Boo's scene, and that takes him to the roof (LM_START_MAP=9
    # alone crashes in the game code: the test shortcut, not the mod).
    @{ n = "bowser"; q = 660; k = "600:START*10,1000:A*6"; s = $false; e = "LM_SKIP_TEST=3000:pos:2312,-550,-6410|LM_BOSS_DRIVE=1|LM_ACCESS_TEST_THROW=150|LM_SETTINGS_AT=100:accessibility.no_ghost_damage=1"
       c = @(@("say", "King Boo gazes at his painting", 1, "King Boo's scene described"), @("say", "Spiked bomb. Vacuum it, then throw it into Bowser's mouth", 1, "fight phase spoken"),
             @("say", "Got it. Left trigger throws at Bowser", 1, "bomb lock and throw target"), @("say", "King Boo is out", 1, "King Boo out spoken")) },
    # The vibration key (2026-12-04): its entries play from the Vibration tab (as rumble here: no DualSense).
    @{ n = "vibkey"; q = 120; k = "600:START*10"; s = $false; e = "LM_ACCESS_WORLD_LOG=1|LM_MENU_CLICK=900:open=Accessibility/Vibration;900:###vibkey1;900:###vibkey6;900:close"
       c = @(@("out", "vibration sample: Pulling a ghost", 1, "the pull sample plays"), @("out", "vibration sample: Locked door", 1, "the locked door sample plays")) },
    @{ n = "menu"; q = 900; k = "600:START*10"; s = $false; e = "LM_MENU_ID_CHECK=exit"
       c = @(,@("out", "sweep done: 0 ID conflicts", 1, "every F1 page, no clashing widgets")) }
)
if ($Only) { $want = $Only -split ","; $scenarios = $scenarios | Where-Object { $want -contains $_.n } }

$run = {
    param($sc, $exe, $App, $Save, $Out)
    $n = $sc.n
    $appDir = Join-Path $Out "app_$n"; $card = Join-Path $Out "card_$n"
    Remove-Item -Recurse -Force $appDir, $card -ErrorAction SilentlyContinue
    Copy-Item -Recurse $App $appDir
    if ($sc.s) { Copy-Item -Recurse $Save $card } else { New-Item -ItemType Directory $card | Out-Null }
    $env:APPDATA = $appDir; $env:LM_CARD_DIR = $card
    foreach ($v in "SDL_JOYSTICK_HIDAPI", "SDL_JOYSTICK_RAWINPUT", "SDL_JOYSTICK_WGI", "SDL_XINPUT_ENABLED", "SDL_JOYSTICK_DIRECTINPUT") { Set-Item "Env:$v" "0" }
    $env:LM_ACCESS = "1"; $env:LM_AUDIO = "0"; $env:SDL_AUDIO_DRIVER = "dummy"; $env:LM_OFFSCREEN = "1"; $env:LM_DESKTOP = "1"; $env:LM_RECOVERY = "0"; $env:LM_BACKGROUND = "1"
    $env:LM_QUIT_AFTER = "$($sc.q)"; $env:LM_ACCESS_LOG = Join-Path $Out "$n.say.log"; $env:LM_SKIP_CUTSCENES = "1"; $env:LM_SKIP_AUTO = "30"; $env:LM_TEST_STATE = "poltergust"
    foreach ($kv in ($sc.e -split '\|')) { if ($kv) { $i = $kv.IndexOf('='); Set-Item -Path ("Env:" + $kv.Substring(0, $i)) -Value $kv.Substring($i + 1) } }
    Remove-Item $env:LM_ACCESS_LOG -ErrorAction SilentlyContinue
    $p = Start-Process $exe -ArgumentList "--input `"$($sc.k)`"" -RedirectStandardOutput (Join-Path $Out "$n.out.log") -RedirectStandardError (Join-Path $Out "$n.err.log") -PassThru
    if (-not $p.WaitForExit(($sc.q + 120) * 1000)) { $p.Kill(); return "KILLED" }
    return "exit $($p.ExitCode)"
}

$results = @{}
$queue = [System.Collections.Queue]::new(); $scenarios | ForEach-Object { $queue.Enqueue($_) }
$jobs = @()
if ($CheckOnly) { $queue.Clear() }
while ($queue.Count -or $jobs) {
    while ($queue.Count -and $jobs.Count -lt $Parallel) {
        $sc = $queue.Dequeue()
        $jobs += Start-Job $run -ArgumentList $sc, "$exe", $App, $Save, $Out -Name $sc.n
    }
    $done = Wait-Job $jobs -Any
    $results[$done.Name] = Receive-Job $done
    Remove-Job $done
    $jobs = @($jobs | Where-Object { $_.Id -ne $done.Id })
}

$fail = 0
foreach ($sc in $scenarios) {
    $n = $sc.n
    "== $n ($($results[$n]))"
    $outLog = Join-Path $Out "$n.out.log"
    if (Select-String -Path $outLog -Pattern "\[hang\]|FATAL|fatal error|crash handler" -Quiet) { "  FAIL  crash or hang reported in $n.out.log"; $fail++ }
    foreach ($c in $sc.c) {
        $file = if ($c[0] -eq "say") { Join-Path $Out "$n.say.log" } else { $outLog }
        $count = if (Test-Path $file) { @(Select-String -Path $file -Pattern $c[1]).Count } else { 0 }
        $ok = if ($c[2] -eq 0) { $count -eq 0 } else { $count -ge $c[2] }
        if (-not $ok) { $fail++ }
        "  {0}  {1} ({2} found)" -f ($(if ($ok) { "pass" } else { "FAIL" }), $c[3], $count)
    }
}
"$fail failed"
