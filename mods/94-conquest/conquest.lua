-- Territory conquest, milestone 0: go to a district level from the Coney streets and come back.
-- boot runs in every Lua state (the front end's and each level's), so this file only defines the mod's
-- table and its rules; coney.lua (the hub) and turf.lua (a district level) set up the prompts.
--
-- The way there is the one the hideout's Rumble menu and 75-sparring use: SetCheckPoint(1) (the hub's
-- checkpoint, so the way back lands in the hub) and MenuLoadLevel("levelNN"). The way back is the same
-- call with "level95", not runNextMission: that one is the story's "mission finished" path.
-- The zone being visited is kept with ModKeep (memory, every Lua state, this run); the visit count is
-- written with ModSave (mod data file, per save profile).

if not Conquest then
  Conquest = {
    -- zone id -> the game's level script it loads. Zone 2 is Tremont (story mission 5, level2).
    zones = {[2] = {level = "level2", name = "Tremont"}},
    HUB = "level95",
  }
  Conquest.Save = ModSave
  Conquest.Load = ModLoad
  Conquest.Keep = ModKeep
  Conquest.Kept = ModKept
end

-- The id of the level running (the game's GetLevelId takes the current index), or nil in the front end.
function Conquest.Level()
  if GetLevelId and GetCurrentLevelIndex then
    return GetLevelId(GetCurrentLevelIndex())
  end
end

-- FlagPos gives a table and HuGetPosition / GetPosition a vector (userdata) with x, y, z; this takes the
-- three numbers out of either (or out of three plain values).
function Conquest.Xyz(a, b, c)
  if type(a) == "number" then
    return a, b, c
  end
  if type(a) == "table" and type(a.x) ~= "number" then
    return a[1], a[2], a[3]
  end
  return a.x, a.y, a.z
end

-- Texts (Spanish: neutral, "tu"; the game font takes Latin-1 escapes: \250 = u acute, \237 = i acute).
function Conquest.Text(zone)
  local z = Conquest.zones[zone]
  if GetLanguage and GetLanguage() == 1 then
    return {go = "Conquista: " .. z.name, goverb = " para ir a " .. z.name,
            back = "Volver a Coney", backverb = " para volver a Coney",
            press = (Platform == 2 and "presionar ") or "pulsa "}
  end
  return {go = "Conquest: " .. z.name, goverb = " to go to " .. z.name,
          back = "Back to Coney", backverb = " to go back to Coney",
          press = "press "}
end

function Conquest.Prompt(title, press, verb)
  return {title = CL.wht .. "<CENTER><SIZE 2.0><BIGFONT>" .. title .. "</BIGFONT>",
          line = CL.gry .. press .. CL.wht .. "<MONEYFONT><ST></MONEYFONT>" .. CL.gry .. verb}
end

-- Leave the hub for a zone. The hub is a story-free state: nothing is marked done, no mission is run.
function Conquest.Go(zone)
  local C = Conquest
  local z = C.zones[zone]
  if not z then
    ModLog("go: no zone " .. tostring(zone))
    return
  end
  C.Keep("zone", tostring(zone))
  ModLog("go: zone " .. zone .. " (" .. z.level .. ") from level " .. tostring(C.Level()))
  if SoundStopMusicTrack then
    SoundStopMusicTrack()
  end
  SetCheckPoint(1)
  MenuLoadLevel(z.level)
end

-- Back to the hub (called from a district level).
function Conquest.Leave()
  local C = Conquest
  ModLog("leave: zone " .. tostring(C.Kept("zone")) .. " back to " .. C.HUB .. " from level " .. tostring(C.Level()))
  if SoundStopMusicTrack then
    SoundStopMusicTrack()
  end
  SetCheckPoint(1)
  MenuLoadLevel(C.HUB)
end

-- In the hub after a visit: count it per profile and forget the zone in memory.
function Conquest.Arrived()
  local C = Conquest
  local z = C.Kept("zone")
  if not z then
    return
  end
  C.Keep("zone", nil)
  local n = tonumber(C.Load("visits." .. z)) or 0
  n = n + 1
  C.Save("visits." .. z, n)
  ModLog("arrived: back from zone " .. z .. ", visit " .. n .. " (level " .. tostring(C.Level()) .. ")")
end

-- A hub that follows a visit counts it (boot runs in the hub's Lua state before the hideout is built).
if Conquest.Level() == 95 then
  Conquest.Arrived()
end

-- Every level start logs which level it is (the proof that the hub and the zone alternate).
do
  ModLog("level " .. tostring(Conquest.Level()) .. " (zone kept: " .. tostring(ModKept("zone")) .. ")")
end
