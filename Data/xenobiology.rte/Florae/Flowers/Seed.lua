function Create(self)
	self.LifeTimer = Timer()
end

function Update(self)
	self.ToSettle = false

	if self.LifeTimer:IsPastSimMS(1000) and self:GetAltitude(0, 0) < 10 then
		self.ToDelete = true
		local createmissile = CreateMOSRotating("Stem", "Xenobiology.rte")
		createmissile.Scale = math.random(0.5, 1.5)
		createmissile.Pos = self.Pos - Vector(0, 8)
		MovableMan:AddParticle(createmissile)
	end
end
