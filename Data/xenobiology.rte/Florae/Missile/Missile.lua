function Create(self)
	self.minframe = 0
	self.maxframe = 0
	self.growthframe = 0
	self.counter = 0
	self.lifetimer = Timer()
	self.stop = 0
end

function Update(self)
	if self.Frame == 7 and self.stop == 0 then
		local seed = CreateMOSRotating("Missile Seedpod", "Xenobiology.rte")
		seed.Pos = self.Pos + Vector(0, -20)
		seed.Vel = Vector(0 + math.random(-0.5, 0.5), -40)
		seed.RotAngle = 0
		MovableMan:AddParticle(seed)
		self.stop = 1
	end

	if self.Frame >= 10 then
		self.ToSettle = true
	end
end
