function Create(self)
	self.LifeTimer = Timer()
end

function Update(self)
	self.ToSettle = false

	local obsray = SceneMan:CastObstacleRay(self.Pos, Vector(0, -7), Vector(), Vector(), self.ID, self.Team, 0, 0)
	if self.LifeTimer:IsPastSimMS(4000) and obsray <= 5 and obsray > 0 then
		self.ToDelete = true
		local createmissile = CreateMOSRotating("Orange Bush", "Xenobiology.rte")
		createmissile.Pos = self.Pos + Vector(0, 8)
		MovableMan:AddParticle(createmissile)
	end
end
