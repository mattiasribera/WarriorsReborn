-- New Bloods in the hideout (after.level95 and after.level95_clubhouse).
--
-- clubhouse.Setup creates the hideout's people (level95 when the hub starts, level95_clubhouse each
-- time the player walks back in from the streets): the extras (ExtraWarriors, and ExtraWarriors2
-- when a chapter has more than nine) from the chapter's WarriorsExtras, the same few New Bloods
-- over and over. The paks of Jones, Malcolm and Lynx cannot be precached before that (a
-- PrecacheWorld while the hub's scripts load stops the chapter script from loading), so the extras
-- are created as the game made them and the mod changes them once the hideout is up:
--
--   start_ms after Setup   QueueFileToPrecache rumble_char_41/43/45.pak + PrecacheWorld(10000, 500, nil)
--   settle_ms later        SetCharacterModel(41/43/45, false) (once per Lua state)
--   model_ms later         each missing New Blood takes a duplicate's place (NewBloods.Choose):
--                          created in that extra's gang, at his spot, given his flag (the spot and
--                          idle animation the hideout gave him) and the hideout's brain
--                          (BrSetType 2, ClubhouseBrainConfig), then the duplicate is deleted.
--                          With no duplicate left, he joins GangExtraWarriors on a free flag.
--
-- A character whose handle is not alive with the asked id is never configured: the round is tried
-- again (up to cfg.tries precaches). In their gangs they share the extras' relations with every
-- hub gang, so the brawls of the hideout treat them like the other extras.

NewBloods.in_hook = 1

-- the extras as {table, index, handle, id}, in slot order (ExtraWarriors, then ExtraWarriors2)
NewBloods.Extras = function()
  local out = {}
  local lists = {{ExtraWarriors, GangExtraWarriors}, {ExtraWarriors2, GangExtraWarriors2}}
  local l = 1
  while lists[l] do
    local t, g = lists[l][1], lists[l][2]
    local i = 1
    while t and t[i] do
      local h = t[i]
      if h ~= NilHandle and HuIsAlive(h) then
        tinsert(out, {t, i, h, HuGetCharType(h), g})
      end
      i = i + 1
    end
    l = l + 1
  end
  return out
end

-- A free flag of the hideout for an added New Blood (the rule of flags.FindUnoccupiedFlag, without
-- its endless search when every flag is taken), or nil.
NewBloods.FreeFlag = function(h)
  if not (CFlagInfo and CFlags and flags and flags.Occupied) then
    return nil
  end
  local i = 1
  while i <= CFlagInfo.numFlags do
    local c = CFlags[i]
    if c and c.loc and c.loc <= 2 and not flags.Occupied(i) and not flags.IsSpecialFlag(i) and
       not flags.IsInWrongSpot(i, h) then
      return i
    end
    i = i + 1
  end
  return nil
end

-- One New Blood made like the game's own extras (ExtraWarriorsConstructor), or nil.
NewBloods.Make = function(id, pos, gang)
  local h = HuCreate(NewBloods.NAMES[id], id, pos, 193, "warr_sw", 0, gang)
  if not NewBloods.Alive(h, id) then
    NewBloods.Log(format("%s (%d) not created (handle %s): paks not ready", NewBloods.NAMES[id], id, tostring(h)))
    return nil
  end
  BrSetType(h, 2)
  HuSetScale(h, 1)
  ClubhouseBrainConfig({h})
  return h
end

-- Puts h on CFlags[f] with the hideout's animation for that spot.
NewBloods.Seat = function(h, f)
  if f and CFlags[f] then
    flags.AssignHumanToFlag(h, f, 0, false)
    anims.AssignClubhouseAnim(f, true)
  end
end

-- Returns 1 when every New Blood is in the hideout.
NewBloods.Place = function()
  local NB = NewBloods
  local ex = NB.Extras()
  local ids = {}
  local i = 1
  while ex[i] do
    ids[i] = ex[i][4]
    i = i + 1
  end
  local swaps, adds = NB.Choose(ids, NB.IDS, NB.KEEP_FIRST)
  local ok = 1
  i = 1
  while swaps[i] do
    local s = swaps[i]
    local e = ex[s[1]]
    local old = e[3]
    local p = GetPosition(old)
    local h = NB.Make(s[3], {p.x, p.y, p.z}, e[5])
    if h then
      local f = flags.FindMyFlag(old)
      if f then
        flags.ClearEmptyFlag(f)
      end
      BrFlush(old)
      HuDelete(old)
      e[1][e[2]] = h
      NB.Seat(h, f)
      NB.Log(format("%s (%d) in the hideout in place of a second %s (%d), flag %s",
        NB.NAMES[s[3]], s[3], WarriorNames and WarriorNames[s[2]] or "extra", s[2], tostring(f)))
    else
      ok = nil
    end
    i = i + 1
  end
  i = 1
  while adds[i] do
    local id = adds[i]
    local gang = GangExtraWarriors
    if not gang then
      -- no extras in this chapter: a gang of their own, friends with every hub gang (0-6)
      if not NB.gang then
        NB.gang = GangCreate(19, "NewBloods", 0, 1)
        local g = 0
        while g <= 6 do
          GangMakeFriends(NB.gang, g)
          g = g + 1
        end
      end
      gang = NB.gang
    end
    local h = NB.Make(id, FlagPos(fWatchWork[1]), gang)
    if h then
      local f = NB.FreeFlag(h)
      NB.Seat(h, f)
      if not ExtraWarriors then
        ExtraWarriors = {}
      end
      tinsert(ExtraWarriors, h)
      NB.Log(format("%s (%d) in the hideout (no duplicate to replace), flag %s", NB.NAMES[id], id, tostring(f)))
    else
      ok = nil
    end
    i = i + 1
  end
  if not swaps[1] and not adds[1] then
    NB.Log("Jones, Malcolm and Lynx already in the hideout")
  end
  return ok
end

NewBloods.Tick = function()
  local NB = NewBloods
  local c = NB.cfg
  local now = GetGameTime()
  NB.ticked = now
  if not NB.state or NB.state == "done" then
    return
  end
  if ENV ~= clubhouse then
    -- the player left: the next Setup starts again
    NB.Log("left the hideout before the New Bloods were placed")
    NB.state = nil
    return
  elseif not ExtraWarriors then
    -- the extras are not there yet
  elseif NB.state == "wait" and now - NB.at >= c.start_ms then
    NB.tries = NB.tries + 1
    NB.QueuePaks()
    PrecacheWorld(10000, 500, nil)
    NB.Log(format("precaching rumble_char_41/43/45.pak (round %d)", NB.tries))
    NB.state, NB.at = "cache", now
  elseif NB.state == "cache" and now - NB.at >= c.settle_ms then
    if not NB.models then
      local m = 1
      while NB.IDS[m] do
        SetCharacterModel(NB.IDS[m], false)
        m = m + 1
      end
      NB.models = 1
    end
    NB.state, NB.at = "model", now
  elseif NB.state == "model" and now - NB.at >= c.model_ms then
    if NB.Place() then
      NB.state = "done"
      return
    elseif NB.tries < c.tries then
      NB.state, NB.at = "wait", now
    else
      NB.Log("gave up: the paks did not load")
      NB.state = "done"
      return
    end
  end
  ScheduleFunc("NewBloods.Tick", c.tick_ms)
end

-- clubhouse.Setup, wrapped: after the game's own setup, start the watch.
NewBloods.Setup = function(...)
  local r = call(NewBloods.setup, arg)
  NewBloods.state, NewBloods.at, NewBloods.tries = "wait", GetGameTime(), 0
  NewBloods.ticked = nil
  NewBloods.Arm()
  return r
end

if clubhouse and clubhouse.Setup and clubhouse.Setup ~= NewBloods.Setup then
  NewBloods.setup = clubhouse.Setup
  clubhouse.Setup = NewBloods.Setup
  NewBloods.Log(MOD_SCRIPT .. ": watching the hideout's extras")
end
-- calls scheduled before the hub's script ran were dropped
if NewBloods.state and NewBloods.state ~= "done" then
  NewBloods.ticked = nil
  NewBloods.Arm()
end

NewBloods.in_hook = nil
