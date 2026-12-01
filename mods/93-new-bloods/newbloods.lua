-- New Bloods (boot; docs/MODDING.md, "New Bloods").
--
-- Jones (CfgChar 41), Malcolm (43) and Lynx (45) are Warriors the game configures and names
-- (level95's WarriorNames still lists them) but never places: in the hideout its tables of extras
-- (WarriorsExtras, per chapter) repeat the other New Bloods (49-54), and the Coney streets' roaming
-- Warriors (CharGenSpawner1) only use 49-54. Their skins are only in their rumble paks
-- (rumble_char_41/43/45.pak), so the game has to precache those before any of them is created:
-- created earlier, HuCreate gives back a dead character.
--
-- This file only defines the mod's table (once per Lua state); the hooks are hideout.lua
-- (after.level95 and after.level95_clubhouse) and streets.lua (after.level95_coney).

NewBloods = {
  IDS = {41, 43, 45},
  NAMES = {[41] = "Jones", [43] = "Malcolm", [45] = "Lynx"},
  -- the first three extras are actors in some chapters' hideout scenes: never replaced
  KEEP_FIRST = 3,
  cfg = {
    tick_ms = 500,      -- the hideout watch
    start_ms = 3000,    -- after the hideout's extras are created, before precaching (the walk in
                        -- through the door precaches the hideout itself meanwhile)
    settle_ms = 5000,   -- after PrecacheWorld, before SetCharacterModel
    model_ms = 1000,    -- after SetCharacterModel, before the first HuCreate
    tries = 3,          -- precache rounds before the hideout gives up
  },
  -- state of the hideout watch: nil (idle), "wait", "cache", "model", "done"
  state = nil,
}

-- Text for the log. Code a hook runs logs as `[mods] new-bloods: ...`; code the game calls later
-- (wrapped functions, ScheduleFunc) runs outside any mod, so it names the mod itself.
NewBloods.Log = function(text)
  if NewBloods.in_hook then
    ModLog(text)
  else
    ModLog("new-bloods: " .. text)
  end
end

NewBloods.IsOurs = function(id)
  return NewBloods.NAMES[id] ~= nil
end

-- The rule (pure: no game calls). `spawned` lists the character ids of the hideout's extras in
-- slot order (ExtraWarriors, then ExtraWarriors2); `ours` the ids to bring in; `keep` how many
-- leading slots are never touched. Every id of `ours` that is not there yet takes the place of a
-- duplicate (an id that is there more than once), the last slots first, so the room keeps its
-- number of people and each New Blood the game shows stays at least once. Returns `swaps`, a list
-- of {slot, old id, new id}, and `adds`, the ids that found no duplicate to replace (in order).
NewBloods.Choose = function(spawned, ours, keep)
  local ids, count = {}, {}
  local n = 0
  while spawned[n + 1] do
    n = n + 1
    ids[n] = spawned[n]
    count[ids[n]] = (count[ids[n]] or 0) + 1
  end
  local swaps, adds = {}, {}
  local m = 1
  while ours[m] do
    local id = ours[m]
    if not count[id] then
      local j, slot = n, nil
      while j > (keep or 0) and not slot do
        local old = ids[j]
        if count[old] > 1 and not NewBloods.IsOurs(old) then
          slot = j
        end
        j = j - 1
      end
      if slot then
        local old = ids[slot]
        count[old] = count[old] - 1
        ids[slot] = id
        tinsert(swaps, {slot, old, id})
      else
        tinsert(adds, id)
      end
      count[id] = 1
    end
    m = m + 1
  end
  return swaps, adds
end

-- The ids put into the Coney streets' roaming-Warriors list: `list` keeps its own ids and its
-- zero (empty) entries take ours, the ones not in it yet. Pure; returns how many were added.
NewBloods.AddToSpawner = function(list, ours)
  local added = 0
  local m = 1
  while ours[m] do
    local id, i, have, free = ours[m], 1, nil, nil
    while list[i] do
      if list[i] == id then
        have = 1
      elseif list[i] == 0 and not free then
        free = i
      end
      i = i + 1
    end
    if not have and free then
      list[free] = id
      added = added + 1
    end
    m = m + 1
  end
  return added
end

-- The three paks, queued for the game's next PrecacheWorld.
NewBloods.QueuePaks = function()
  local m = 1
  while NewBloods.IDS[m] do
    QueueFileToPrecache("rumble_char_" .. NewBloods.IDS[m] .. ".pak")
    m = m + 1
  end
end

-- A character handle is usable only when the game made the character we asked for.
NewBloods.Alive = function(h, id)
  return h and h ~= NilHandle and HuIsAlive(h) and HuGetCharType(h) == id
end

-- The hideout watch runs every tick_ms while there is something to do. Arm starts it again when it
-- is overdue: the hub's script drops calls scheduled before it, and a flush of every scheduled
-- function (level95 does one when the player walks out or in) stops it too.
NewBloods.Arm = function()
  local now = GetGameTime()
  if not NewBloods.ticked or now - NewBloods.ticked > 4 * NewBloods.cfg.tick_ms then
    NewBloods.ticked = now
    ScheduleFunc("NewBloods.Tick", NewBloods.cfg.tick_ms)
  end
end

if FlushScheduledFuncs and not NewBloods.flush then
  NewBloods.flush = FlushScheduledFuncs
  FlushScheduledFuncs = function(...)
    local r = call(NewBloods.flush, arg)
    if (arg.n == 0 or arg[1] == nil) and NewBloods.state and NewBloods.state ~= "done" then
      NewBloods.ticked = nil
      NewBloods.Arm()
    end
    return r
  end
end
