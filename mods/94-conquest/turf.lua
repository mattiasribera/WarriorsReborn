-- Zone side (after.level2): the "back" prompt where the player starts. level2 is the story's mission 5
-- ("Look around Tremont for Orphans"): the mod does not touch its mission logic, it only offers a way out
-- that is not the mission's own (so nothing is completed and no story progress is written).
Conquest.tries = 0

function Conquest.BackPrompt()
  local C = Conquest
  if not (CL and CL.wht and player and HuIsInScene and HuIsInScene(player)) then
    C.tries = C.tries + 1
    if C.tries < 120 then
      ScheduleFunc("Conquest.BackPrompt", 1000)
    else
      ModLog("no back spot (the player never came up)")
    end
    return
  end
  local x, y, z = C.Xyz(HuGetPosition(player))
  local t = C.Text(2)
  C.backPrompt = C.Prompt(t.back, t.press, t.backverb)
  C.backFlag = AddFlag("fModConquestBack", {x, y, z}, 0, 0, 0)
  SetMsgHandlerEx(C.backFlag, 0, "Conquest.OnBack", C.backPrompt.title, C.backPrompt.line)
  ModLog("back spot added at " .. floor(x) .. " " .. floor(y) .. " " .. floor(z))
end

function Conquest.OnBack(flag, who)
  if who and HuIsAPlayer and not HuIsAPlayer(who) then return end
  Conquest.Leave()
  return true
end

Conquest.BackPrompt()
