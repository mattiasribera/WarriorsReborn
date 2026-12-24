-- Hub side (after.level95_coney): the "go" prompt on the Coney streets, a few steps from the hideout
-- door (the game's fClubenter flag), and the count of a visit just ended. The prompt is the game's own
-- walk-up message (AddFlag + SetMsgHandlerEx, as 95-jukebox), set up once the follow camera exists.
Conquest.tries = 0
Conquest.OFFSET = {4, 0, 0}

function Conquest.GoPrompt()
  local C = Conquest
  if not (Cameras and Cameras.follow and CL and CL.wht and fClubenter and fClubenter[1]) then
    C.tries = C.tries + 1
    if C.tries < 60 then
      ScheduleFunc("Conquest.GoPrompt", 1000)
    else
      ModLog("no conquest spot (the hub camera or the door flag never came up)")
    end
    return
  end
  local x, y, z = C.Xyz(FlagPos(fClubenter[1]))
  local t = C.Text(2)
  C.goPrompt = C.Prompt(t.go, t.press, t.goverb)
  C.goFlag = AddFlag("fModConquest", {x + C.OFFSET[1], y + C.OFFSET[2], z + C.OFFSET[3]}, 0, 0, 0)
  SetMsgHandlerEx(C.goFlag, 0, "Conquest.OnGo", C.goPrompt.title, C.goPrompt.line)
  ModLog("conquest spot added at " .. floor(x + C.OFFSET[1]) .. " " .. floor(y) .. " " .. floor(z))
end

function Conquest.OnGo(flag, who)
  if who and HuIsAPlayer and not HuIsAPlayer(who) then return end
  if InsideClubhouse then return end
  Conquest.Go(2)
  return true
end

Conquest.GoPrompt()
