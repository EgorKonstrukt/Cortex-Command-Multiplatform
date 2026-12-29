function Create(self)
	self.JamCheckTimer = Timer()
	self.ActivationTimer = Timer()
	self.BackpackPlaced = false
end

function Update(self)
	--Jamming logic
	if
		self:IsActivated()
		and self.ActivationTimer ~= nil
		and self.ActivationTimer:IsPastSimMS(5000)
		and self.JamCheckTimer ~= nil
		and self.JamCheckTimer:IsPastSimMS(200)
		and math.random() < 0.0009
	then
		self.JamCheckTimer:Reset()
		self:Reload()
	end
	if not self:IsActivated() and self.ActivationTimer ~= nil then
		self.ActivationTimer:Reset()
	end

	--Backpack attachment
	local actor = MovableMan:GetMOFromID(self.RootID)
	if
		MovableMan:IsActor(actor)
		and (self.Magazine ~= nil and self.Magazine.PresetName == "Magazine Ratling Gun")
		and self.BackpackPlaced ~= true
	then
		local backpack = CreateMOSRotating("Ratling Gun Backpack", "skaven.rte")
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
	if self.RootID == self.ID and (self.Magazine == nil or self.Magazine.PresetName == "Infinite Belt Ratling Gun") then
		self:SetNextMagazineName("Magazine Ratling Gun")
		self:Reload()
	end
	--Remove infinite belt if backpack has been lost
	if MovableMan:IsActor(actor) and ToAHuman(actor).Head ~= nil and ToAHuman(actor).Head.Sharpness ~= 2 then
		self:SetNextMagazineName("Magazine Ratling Gun")
		if self.Magazine ~= nil and self.Magazine.PresetName ~= "Magazine Ratling Gun" then
			self:Reload()
		end
	end
end
