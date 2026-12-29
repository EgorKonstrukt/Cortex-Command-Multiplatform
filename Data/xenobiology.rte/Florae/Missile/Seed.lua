function Create(self)
	self.LifeTimer = Timer()
end

function Update(self)
	self.ToSettle = false

	if self.LifeTimer:IsPastSimMS(math.random(6000, 10000)) then
		self.ToDelete = true
		local createmissile = CreateMOSRotating("Missile", "Xenobiology.rte")
		createmissile.Scale = math.random(0.6, 1.2)
		createmissile.Pos = self.Pos
		MovableMan:AddParticle(createmissile)
	end
end
