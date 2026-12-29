function Create(self)
	self.lTimer = Timer()
end

function Update(self)
	if self.lTimer:IsPastSimMS(2300) or self.Vel.Largest < 10 then
		expl = CreateAEmitter("Tesla Rifle Impact 1", "Untitled.rte")
		expl.Pos = self.Pos
		expl.Team = self.Team
		MovableMan:AddParticle(expl)
		self.ToDelete = true
	end
end
