-- New Bloods on the Coney streets (after.level95_coney).
--
-- level95_coney is loaded each time the player walks out of the hideout. Its coney.Setup picks the
-- roaming Warriors' list (CharGenSpawner1: 49-51 or 52-54, then zeros) and rgangs.Setup gives it to
-- the two WarriorRoam spawners (GangAddSpawner); coney.WarrNet gives each roaming Warrior a partner
-- picked from the same list. The mod puts Jones, Malcolm and Lynx in the list's empty entries just
-- before rgangs.Setup, so the streets' roaming pairs are drawn from six New Bloods instead of three.
-- The spawners make no more people than before (the hub's SetSpawnMax and character pool are
-- untouched).
--
-- Their paks are precached the way the hub precaches its mini-games' gangs: roam.PreloadCharacters
-- (false) queues rumble_char_<id>.pak right before the PrecacheWorld of the walk out of the door
-- (and of the return from a mini-game), and roam.PreloadCharacters(true) right after it calls
-- SetCharacterModel for every id in roam.PreloadedCharacters; the mod adds its three ids there, so
-- the game also unloads them at the next round (roam.UnloadCharacters). The spawners wait at least
-- 5 s before their first Warrior. coney.SetUpModels, which loads the street spawners' models before
-- any precache, is run without the three ids.

NewBloods.in_hook = 1

NewBloods.RgangsSetup = function(...)
  if CharGenSpawner1 then
    local n = NewBloods.AddToSpawner(CharGenSpawner1, NewBloods.IDS)
    NewBloods.Log(format("roaming Warriors: %d New Bloods added (%s)", n, NewBloods.ListText(CharGenSpawner1)))
  end
  return call(NewBloods.rgangs_setup, arg)
end

NewBloods.PreloadCharacters = function(load)
  local r = call(NewBloods.preload, {load})
  if not load and roam.PreloadedCharacters then
    local m = 1
    while NewBloods.IDS[m] do
      local id = NewBloods.IDS[m]
      tinsert(roam.PreloadedCharacters, id)
      m = m + 1
    end
    NewBloods.QueuePaks()
    NewBloods.Log("streets: rumble_char_41/43/45.pak queued with the walk's precache")
  end
  return r
end

-- coney.SetUpModels(on) without the three ids (they load after their paks, above)
NewBloods.SetUpModels = function(...)
  local list, saved = CharGenSpawner1, {}
  local i = 1
  while list and list[i] do
    if NewBloods.IsOurs(list[i]) then
      saved[i] = list[i]
      list[i] = 0
    end
    i = i + 1
  end
  local r = call(NewBloods.setupmodels, arg)
  for k, v in saved do
    list[k] = v
  end
  return r
end

NewBloods.ListText = function(list)
  local s, i = "", 1
  while list[i] do
    if list[i] ~= 0 then
      s = s .. ((s == "" and "") or " ") .. list[i]
    end
    i = i + 1
  end
  return s
end

if rgangs and rgangs.Setup and roam and roam.PreloadCharacters and coney and coney.SetUpModels then
  NewBloods.rgangs_setup = rgangs.Setup
  rgangs.Setup = NewBloods.RgangsSetup
  NewBloods.preload = roam.PreloadCharacters
  roam.PreloadCharacters = NewBloods.PreloadCharacters
  NewBloods.setupmodels = coney.SetUpModels
  coney.SetUpModels = NewBloods.SetUpModels
  NewBloods.Log("streets: Jones, Malcolm and Lynx join the roaming Warriors")
else
  NewBloods.Log("streets: level95_coney is not the expected script; nothing changed")
end

NewBloods.in_hook = nil
