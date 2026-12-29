function Create(self)
	self.timer = Timer()
end
function Update(self)
	if self.timer:IsPastSimMS(3000) then
		self:GibThis()
	end
end

function Destroy(self)
	self.crab = CreateACrab("Scarab")
	self.crab.Pos = self.Pos
	self.crab.Team = self.Team
	MovableMan:AddActor(self.crab)
end
