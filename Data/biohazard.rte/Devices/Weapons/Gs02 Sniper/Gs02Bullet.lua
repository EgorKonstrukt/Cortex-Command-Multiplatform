function Create(self)
	self.acid = CreateAEmitter("Gas Emitter Gs02")
	self.acid.Team = self.Team
	self.acid.VelX = math.random() * 5
	self.acid.VelY = math.random() * 5
end

function Destroy(self)
	self.acid.Pos = self.Pos
	MovableMan:AddParticle(self.acid)
end
