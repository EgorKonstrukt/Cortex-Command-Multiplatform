function Create(self)
	self.explode = false -- set false to stop creating turrets when destroyed on the ground
	-- self.owner = self.Team
end

function Update(self)
	--Only works when thrown
	if self:IsActivated() then
		self.explode = true
	end
	--Get the holder.
	local newHolder = MovableMan:GetMOFromID(self.RootID)
	if MovableMan:IsActor(newHolder) then
		self.owner = newHolder.Team
	end
end

function Destroy(self)
	if self.explode == true then
		self.crab = CreateACrab("Portable Turret")
		self.crab.Pos = self.Pos
		self.crab.Team = self.owner
		self.crab.AIMode = Actor.AIMODE_SENTRY
		MovableMan:AddActor(self.crab)
	end
end
