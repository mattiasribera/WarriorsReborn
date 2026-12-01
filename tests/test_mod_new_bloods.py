"""Runs the New Bloods mod (mods/93-new-bloods) under a Lua 4.0 interpreter with stand-in game
functions, the way the runtime runs it: `boot` (newbloods.lua) in the Lua state, `after.level95`
(hideout.lua) after the hub's script, `after.level95_coney` (streets.lua) after the streets' script.
It needs no game data. The interpreter is $LUA4, else ~/tools/lua-4.0.1/bin/lua; the test is
skipped without one.
"""
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MOD = os.path.join(ROOT, "mods", "93-new-bloods")
LUA4 = os.environ.get("LUA4") or os.path.expanduser("~/tools/lua-4.0.1/bin/lua")

# Stand-ins. CALLS records engine calls as text. Characters are handles 1000+n; CHARS[h] holds the
# id of a live one. READY says whether the paks are in memory (HuCreate of 41/43/45 is dead before).
STUBS = r"""
CALLS = {}
function rec(s) tinsert(CALLS, s) end
function dump() local i = 1 while CALLS[i] do print(CALLS[i]) i = i + 1 end CALLS = {} end
ModLog = function(s) rec("log " .. s) end
NilHandle = 0
NOW = 0
GetGameTime = function() return NOW end
SCHED = {}
ScheduleFunc = function(name, ms) SCHED[name] = NOW + ms end
FlushScheduledFuncs = function(name) if name then SCHED[name] = nil else SCHED = {} end rec("flush") end
-- run every scheduled call that is due, ms at a time, until `until` ms
function advance(ms, step)
  local stop = NOW + ms
  while NOW < stop do
    NOW = NOW + (step or 100)
    for name, at in SCHED do
      if at <= NOW then SCHED[name] = nil dostring(name .. "()") end
    end
  end
end
READY = nil
CHARS = {}
NEXT = 1000
POS = {}
HuCreate = function(name, id, pos, heading, model, a, gang)
  NEXT = NEXT + 1
  if (id == 41 or id == 43 or id == 45) and not READY then
    rec("HuCreate " .. name .. " dead") return NEXT
  end
  CHARS[NEXT] = id POS[NEXT] = pos
  rec(format("HuCreate %s %d gang %s", name, id, tostring(gang)))
  return NEXT
end
HuIsAlive = function(h) if CHARS[h] then return 1 end end
HuGetCharType = function(h) return CHARS[h] or 0 end
HuDelete = function(h) rec("HuDelete " .. HuGetCharType(h)) CHARS[h] = nil end
BrFlush = function(h) end
BrSetType = function(h, t) rec("BrSetType " .. HuGetCharType(h) .. " " .. t) end
HuSetScale = function(h, s) end
ClubhouseBrainConfig = function(t) rec("brain " .. HuGetCharType(t[1])) end
VEC = {x = 0, y = 0, z = 0}
GetPosition = function(h) local p = POS[h] or {0, 0, 0} VEC.x = p[1] VEC.y = p[2] VEC.z = p[3] return VEC end
FlagPos = function(f) return {9, 9, 9} end
fWatchWork = {1}
QueueFileToPrecache = function(f) rec("queue " .. f) end
PrecacheWorld = function(a, b, c) rec("PrecacheWorld " .. tostring(c)) READY = 1 end
SetCharacterModel = function(id, off) rec("SetCharacterModel " .. id .. " " .. tostring(off)) end
GangCreate = function(t, name) rec("GangCreate " .. name) return 50 end
GangMakeFriends = function(a, b) rec("friends " .. b) end
WarriorNames = {[49] = "Terrence", [50] = "West", [51] = "Ace", [52] = "Rhino", [53] = "Cody", [54] = "Royce"}
false = nil
-- the hideout's flags: CFlags[f].occupied
CFlagInfo = {numFlags = 0}
CFlags = {}
flags = {}
flags.Occupied = function(f) return CFlags[f] and CFlags[f].occupied ~= NilHandle end
flags.IsSpecialFlag = function(f) return nil end
flags.IsInWrongSpot = function(f, h) return nil end
flags.FindMyFlag = function(h) for f, c in CFlags do if c.occupied == h then return f end end end
flags.ClearEmptyFlag = function(f) CFlags[f].occupied = NilHandle end
flags.AssignHumanToFlag = function(h, f, s, t) CFlags[f].occupied = h rec("flag " .. f .. " " .. HuGetCharType(h)) end
anims = {}
anims.AssignClubhouseAnim = function(f, on) rec("anim " .. f) end
-- a hub with these extras (ids), each on his own flag, and n free flags after them
function hub(ids, ids2, free)
  clubhouse = {}
  clubhouse.Setup = function() rec("game Setup") end
  ENV = clubhouse
  GangExtraWarriors = 3 GangExtraWarriors2 = 4
  ExtraWarriors, ExtraWarriors2 = {}, nil
  local i = 1
  while ids[i] do
    ExtraWarriors[i] = HuCreate("E", ids[i], {i, 0, 0}, 0, "", 0, 3)
    CFlagInfo.numFlags = CFlagInfo.numFlags + 1
    CFlags[CFlagInfo.numFlags] = {occupied = ExtraWarriors[i], loc = 1}
    i = i + 1
  end
  if ids2 then
    ExtraWarriors2 = {}
    i = 1
    while ids2[i] do ExtraWarriors2[i] = HuCreate("E", ids2[i], {i, 1, 0}, 0, "", 0, 4) i = i + 1 end
  end
  for k = 1, (free or 0) do
    CFlagInfo.numFlags = CFlagInfo.numFlags + 1
    CFlags[CFlagInfo.numFlags] = {occupied = NilHandle, loc = 1}
  end
  CALLS = {}
  MOD_SCRIPT = "level95"
  dofile(MODDIR .. "/hideout.lua")
end
function ids_of(t) local s, i = "", 1 while t and t[i] do s = s .. HuGetCharType(t[i]) .. " " i = i + 1 end return s end
MOD_SCRIPT = "config_normal"
dofile(MODDIR .. "/newbloods.lua")
"""


def run_lua(body):
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "t.lua")
        with open(path, "w", encoding="latin-1") as f:
            f.write('MODDIR = "%s"\n' % MOD + STUBS + body + "\ndump()\n")
        res = subprocess.run([LUA4, path], capture_output=True, encoding="latin-1", timeout=30)
        if res.returncode != 0 or "error" in res.stderr:
            raise AssertionError(res.stdout + res.stderr)
        return res.stdout.splitlines()


def choose(spawned, keep=3):
    """NewBloods.Choose on a list of ids: (swaps as 'slot:old>new', adds)."""
    t = "{" + ",".join(str(i) for i in spawned) + "}"
    out = run_lua("""
        local s, a = NewBloods.Choose(%s, NewBloods.IDS, %d)
        local i, txt = 1, "SWAPS"
        while s[i] do txt = txt .. " " .. s[i][1] .. ":" .. s[i][2] .. ">" .. s[i][3] i = i + 1 end
        print(txt)
        txt, i = "ADDS", 1
        while a[i] do txt = txt .. " " .. a[i] i = i + 1 end
        print(txt)""" % (t, keep))
    swaps = [l for l in out if l.startswith("SWAPS")][0].split()[1:]
    adds = [l for l in out if l.startswith("ADDS")][0].split()[1:]
    return swaps, adds


@unittest.skipUnless(shutil.which(LUA4) or os.path.exists(LUA4), "no Lua 4.0 interpreter")
class ChooseTest(unittest.TestCase):
    def test_duplicates_from_the_last_slot_make_room(self):
        # a chapter's nine extras: Terrence, West and Royce twice
        self.assertEqual(choose([49, 50, 54, 49, 50, 51, 52, 53, 54]),
                         (["9:54>41", "5:50>43", "4:49>45"], []))

    def test_second_gang_repeats_are_replaced_first(self):
        # twelve extras: the second gang (slots 10-12) repeats the first three
        self.assertEqual(choose([52, 53, 51, 49, 50, 51, 52, 53, 54, 52, 53, 51]),
                         (["12:51>41", "11:53>43", "10:52>45"], []))

    def test_without_duplicates_they_are_added(self):
        self.assertEqual(choose([53, 52, 54]), ([], ["41", "43", "45"]))

    def test_scene_actors_in_the_first_slots_are_kept(self):
        self.assertEqual(choose([49, 49, 50, 50]), (["4:50>41"], ["43", "45"]))

    def test_one_already_there_is_not_added_again(self):
        self.assertEqual(choose([41, 49, 49, 50, 50], keep=0), (["5:50>43", "3:49>45"], []))


@unittest.skipUnless(shutil.which(LUA4) or os.path.exists(LUA4), "no Lua 4.0 interpreter")
class HideoutTest(unittest.TestCase):
    def test_swapped_after_the_paks_load(self):
        out = run_lua("""
            hub({49, 50, 54, 49, 50, 51, 52, 53, 54})
            clubhouse.Setup()
            advance(2900) print("EARLY " .. ids_of(ExtraWarriors))
            advance(10000) print("LATE " .. ids_of(ExtraWarriors))""")
        self.assertIn("log level95: watching the hideout's extras", out)
        self.assertIn("EARLY 49 50 54 49 50 51 52 53 54 ", out)
        self.assertIn("LATE 49 50 54 45 43 51 52 53 41 ", out)
        # precache first, then the models, then the characters
        order = [l for l in out if l.startswith(("queue", "PrecacheWorld", "SetCharacterModel", "HuCreate Jones"))]
        self.assertEqual(order, ["queue rumble_char_41.pak", "queue rumble_char_43.pak", "queue rumble_char_45.pak",
                                 "PrecacheWorld nil", "SetCharacterModel 41 nil", "SetCharacterModel 43 nil",
                                 "SetCharacterModel 45 nil", "HuCreate Jones 41 gang 3"])
        self.assertIn("log new-bloods: precaching rumble_char_41/43/45.pak (round 1)", out)
        self.assertIn("log new-bloods: Jones (41) in the hideout in place of a second Royce (54), flag 9", out)
        self.assertIn("log new-bloods: Malcolm (43) in the hideout in place of a second West (50), flag 5", out)
        self.assertIn("log new-bloods: Lynx (45) in the hideout in place of a second Terrence (49), flag 4", out)
        self.assertIn("HuDelete 54", out)
        self.assertIn("flag 9 41", out)
        self.assertIn("anim 9", out)
        self.assertIn("BrSetType 41 2", out)
        self.assertIn("brain 41", out)

    def test_second_gang_member_keeps_his_gang(self):
        out = run_lua("""
            hub({52, 53, 51, 49, 50, 51, 52, 53, 54}, {52, 53, 51})
            clubhouse.Setup() advance(10000)
            print("FIRST " .. ids_of(ExtraWarriors)) print("SECOND " .. ids_of(ExtraWarriors2))""")
        self.assertIn("FIRST 52 53 51 49 50 51 52 53 54 ", out)
        self.assertIn("SECOND 45 43 41 ", out)
        self.assertIn("HuCreate Jones 41 gang 4", out)

    def test_added_on_a_free_flag_without_duplicates(self):
        out = run_lua("""
            hub({53, 52, 54}, nil, 2)
            clubhouse.Setup() advance(10000) print("EXTRAS " .. ids_of(ExtraWarriors))""")
        self.assertIn("EXTRAS 53 52 54 41 43 45 ", out)
        self.assertIn("log new-bloods: Jones (41) in the hideout (no duplicate to replace), flag 4", out)
        self.assertIn("log new-bloods: Malcolm (43) in the hideout (no duplicate to replace), flag 5", out)
        self.assertIn("log new-bloods: Lynx (45) in the hideout (no duplicate to replace), flag nil", out)

    def test_dead_handle_is_never_configured(self):
        # the paks never load: no character is configured or deleted, three rounds, then it gives up
        out = run_lua("""
            PrecacheWorld = function() rec("PrecacheWorld") end
            hub({49, 50, 54, 49, 50, 51, 52, 53, 54})
            clubhouse.Setup() advance(60000) print("EXTRAS " .. ids_of(ExtraWarriors))""")
        self.assertIn("EXTRAS 49 50 54 49 50 51 52 53 54 ", out)
        self.assertIn("HuCreate Jones dead", out)
        self.assertFalse([l for l in out if l.startswith(("BrSetType", "brain", "HuDelete", "flag "))])
        self.assertEqual(len([l for l in out if l == "PrecacheWorld"]), 3)
        self.assertIn("log new-bloods: gave up: the paks did not load", out)

    def test_leaving_stops_the_watch(self):
        out = run_lua("""
            hub({49, 50, 54, 49})
            clubhouse.Setup() advance(1000) ENV = {} advance(10000)""")
        self.assertIn("log new-bloods: left the hideout before the New Bloods were placed", out)
        self.assertFalse([l for l in out if l.startswith(("queue", "HuCreate Jones"))])

    def test_flush_of_every_call_rearms_the_watch(self):
        out = run_lua("""
            hub({49, 50, 54, 49, 50, 51, 52, 53, 54})
            clubhouse.Setup() advance(1000) FlushScheduledFuncs() advance(10000)
            print("EXTRAS " .. ids_of(ExtraWarriors))""")
        self.assertIn("EXTRAS 49 50 54 45 43 51 52 53 41 ", out)


@unittest.skipUnless(shutil.which(LUA4) or os.path.exists(LUA4), "no Lua 4.0 interpreter")
class StreetsTest(unittest.TestCase):
    STREETS = """
        rgangs, roam, coney = {}, {}, {}
        rgangs.Setup = function() rec("spawner " .. NewBloods.ListText(CharGenSpawner1)) end
        roam.PreloadedCharacters = {}
        roam.PreloadCharacters = function(load)
          if load then
            local i = 1 while roam.PreloadedCharacters[i] do SetCharacterModel(roam.PreloadedCharacters[i], 0) i = i + 1 end
          else
            roam.PreloadedCharacters = {} rec("game preload")
          end
        end
        coney.SetUpModels = function(on)
          local i = 1 while CharGenSpawner1[i] do if CharGenSpawner1[i] ~= 0 then rec("model " .. CharGenSpawner1[i]) end i = i + 1 end
        end
        MOD_SCRIPT = "level95_coney"
        dofile(MODDIR .. "/streets.lua")
        CharGenSpawner1 = {50, 51, 49, 0, 0, 0, 0, 0, 0, 0}
    """

    def test_roaming_list_preload_and_models(self):
        out = run_lua(self.STREETS + """
            rgangs.Setup() coney.SetUpModels(0)
            roam.PreloadCharacters(nil) PrecacheWorld(10000, 500, nil) roam.PreloadCharacters(1)""")
        self.assertIn("log streets: Jones, Malcolm and Lynx join the roaming Warriors", out)
        self.assertIn("spawner 50 51 49 41 43 45", out)
        self.assertIn("log new-bloods: roaming Warriors: 3 New Bloods added (50 51 49 41 43 45)", out)
        # the streets' own models load at once, the three only after their paks
        models = [l for l in out if l.startswith("model ")]
        self.assertEqual(models, ["model 50", "model 51", "model 49"])
        order = [l for l in out if l.startswith(("game preload", "queue", "PrecacheWorld", "SetCharacterModel"))]
        self.assertEqual(order, ["game preload", "queue rumble_char_41.pak", "queue rumble_char_43.pak",
                                 "queue rumble_char_45.pak", "PrecacheWorld nil", "SetCharacterModel 41 0",
                                 "SetCharacterModel 43 0", "SetCharacterModel 45 0"])

    def test_added_once(self):
        out = run_lua(self.STREETS + "rgangs.Setup() rgangs.Setup()")
        self.assertIn("log new-bloods: roaming Warriors: 0 New Bloods added (50 51 49 41 43 45)", out)

    def test_other_script_is_left_alone(self):
        out = run_lua("rgangs = nil MOD_SCRIPT = 'level95_coney' dofile(MODDIR .. '/streets.lua')")
        self.assertIn("log streets: level95_coney is not the expected script; nothing changed", out)


if __name__ == "__main__":
    unittest.main()
