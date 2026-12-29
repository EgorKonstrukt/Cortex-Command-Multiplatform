function Create(self)
	self.lifetimer = Timer()
end

function Update(self)
	self.ToSettle = false
	if self.lifetimer:IsPastSimMS(500) == true and self:GetAltitude(0, 0) < 1 then
		self.ToDelete = true
		if SceneMan:CastStrengthRay(self.Pos, Vector(0, 1), 81, Vector(), 0, 144, true) == false then
			local grass = CreateMOSRotating("Red Grass", "Xenobiology.rte")
			grass.Mass = 1.1
			grass.Pos = self.Pos - Vector(3, -3)
			grass.Vel = Vector(0, 0)
			grass.RotAngle = 0
			MovableMan:AddParticle(grass)

			local grassb = CreateMOSRotating("Red Grass", "Xenobiology.rte")
			grassb.Mass = 1
			grassb.Pos = self.Pos + Vector(3, -3)
			grassb.Vel = Vector(0, 0)
			grassb.RotAngle = 0
			MovableMan:AddParticle(grassb)
		end
	end
end
