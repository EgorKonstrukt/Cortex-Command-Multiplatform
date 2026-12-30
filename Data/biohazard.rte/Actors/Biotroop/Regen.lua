function Create(self)
	self.RegenTimer = Timer()
end

function Update(self)
	for Act in MovableMan.Actors do
		if self:IsAttachedTo(Act) == true and Act.Health < 100 then
			if self.RegenTimer:IsPastSimMS(2000) then
				Act.Health = Act.Health + 1
				local Cross = CreateMOSParticle("Particle Heal Effect", "Base.rte")
				Cross.Pos = Act.Pos + Vector(0, -Act.Height * 0.5 - 2 + 4)
				MovableMan:AddParticle(Cross)
				self.RegenTimer:Reset()
			end
		end
	end
end
