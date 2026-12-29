function Create(self) end

function Update(self)
	if self.Frame >= 2 then
		self.ToDelete = true
		local explosion = CreateMOSRotating("Missile Plant Explosion", "Xenobiology.rte")
		explosion.Pos = self.Pos
		MovableMan:AddParticle(explosion)
		explosion:GibThis()
	end
end
