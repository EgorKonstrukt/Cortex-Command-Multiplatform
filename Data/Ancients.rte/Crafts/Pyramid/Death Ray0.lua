function DeathRay(self)
	self.timer = Timer()
	if self.timer:IsPastSimMS(1000) then
		self.ray = CreateAEmitter("Pyramid Ray", "RTE.Ancients")
		self.ray.Pos = self.Pos
		self.ray.Team = self.Team
		self.ray.Vel = self.Vel
		MovableMan:AddParticle(self.ray)
	end
end
