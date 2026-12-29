function Create(self)
	self.lifetimer = Timer()
end

function Update(self)
	self.ToSettle = false
	if self.lifetimer:IsPastSimMS(500) == true and self:GetAltitude(0, 0) < 1 then
		self.ToDelete = true
		if SceneMan:CastStrengthRay(self.Pos, Vector(0, 1), 81, Vector(), 0, 144, true) == false then
			local grass = CreateMOSRotating("Grey Moss", "Xenobiology.rte")
			grass.Pos = self.Pos
			grass.Vel = Vector(0, 0)
			grass.RotAngle = 0
			grass.Mass = self.Mass
			MovableMan:AddParticle(grass)
		end
	end
end
