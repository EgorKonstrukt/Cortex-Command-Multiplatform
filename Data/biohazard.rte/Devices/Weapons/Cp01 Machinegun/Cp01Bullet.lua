function Create(self)
	self.acid = CreateAEmitter("Friendly Acid")
	self.acid.Team = self.Team
end

function Destroy(self)
	self.acid.Vel = self.Vel
	self.acid.Pos = self.Pos
	MovableMan:AddParticle(self.acid)
end
