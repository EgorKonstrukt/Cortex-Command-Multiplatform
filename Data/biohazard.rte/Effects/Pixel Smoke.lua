function Create(self)
	self.smoke = CreateMOSParticle("Acid Smoke Ball 0")
	self.smoke.Vel = Vector((math.random() * 5) + 2, 0):RadRotate(math.random() * 1.552)
end

function Destroy(self)
	self.smoke.Pos = self.Pos
	MovableMan:AddParticle(self.smoke)
end
