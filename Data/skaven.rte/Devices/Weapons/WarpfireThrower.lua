function Create(self)
	self.BackpackPlaced = false
end

function Update(self)
	--Backpack attachment
	local actor = MovableMan:GetMOFromID(self.RootID)
	if
		MovableMan:IsActor(actor)
		and (self.Magazine ~= nil and self.Magazine.PresetName == "Magazine Warpfire Thrower")
		and self.BackpackPlaced ~= true
	then
		local backpack = CreateMOSRotating("Warpfire Thrower Backpack", "skaven.rte")
		if backpack then
			backpack.Pos = actor.Pos
			backpack.Vel = Vector(0, 0)
			backpack.Team = actor.Team
			backpack.Sharpness = self.RootID
			MovableMan:AddParticle(backpack)
			self.BackpackPlaced = true
		end
	end

	--Ensure no infinite belts if dropped
	if
		self.RootID == self.ID
		and (self.Magazine == nil or self.Magazine.PresetName == "Infinite Hose Warpfire Thrower")
	then
		self:SetNextMagazineName("Magazine Warpfire Thrower")
		self:Reload()
	end
	--Remove infinite belt if backpack has been lost
	if MovableMan:IsActor(actor) and ToAHuman(actor).Head ~= nil and ToAHuman(actor).Head.Sharpness ~= 3 then
		self:SetNextMagazineName("Magazine Warpfire Thrower")
		if self.Magazine ~= nil and self.Magazine.PresetName ~= "Magazine Warpfire Thrower" then
			self:Reload()
		end
	end
end
