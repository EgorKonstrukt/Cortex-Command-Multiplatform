require("AI/NativeHumanAI");

-- Framabot is an optional alternative AI provided by the Framabot mod. When the mod is loaded and
-- configured for this team, it replaces the native AI. See Framabot.rte/AI/FramabotLoader.lua.
local function UseFramabot(actor)
	return FramabotAI ~= nil and FramabotAI.IsEnabledForTeam ~= nil and FramabotAI:IsEnabledForTeam(actor.Team);
end

function Create(self)
	if UseFramabot(self) then
		self.AI = FramabotAI:Create(self);
	else
		self.AI = NativeHumanAI:Create(self);
	end
end
function ThreadedUpdateAI(self)
	self.AI:Update(self);
end
function Destroy(self)
	self.AI:Destroy(self);
end
