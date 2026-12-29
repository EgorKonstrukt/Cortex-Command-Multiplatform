function Create(self)
	self.LifeTimer = Timer()
end

function Update(self)
	self.ToSettle = false

	if self.LifeTimer:IsPastSimMS(math.random(6000, 10000)) then
		self.ToDelete = true
		local createmissile = CreateMOSRotating("Blue Bush", "Xenobiology.rte")
		createmissile.Pos = self.Pos - Vector(0, 10)
		MovableMan:AddParticle(createmissile)
	end
end
