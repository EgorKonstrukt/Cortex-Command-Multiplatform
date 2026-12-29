function Create(self)
	self.LifeTimer = Timer()
end

function Update(self)
	self.ToSettle = false

	if self.LifeTimer:IsPastSimMS(1000) and self:GetAltitude(0, 0) < 20 then
		self.ToDelete = true
		local createseed = CreateMOSRotating("Spinner2", "Xenobiology.rte")
		createseed.Pos = self.Pos - Vector(0, 2)
		MovableMan:AddParticle(createseed)
	end
end
