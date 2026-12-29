function Create(self)
	self.Mass = self.Mass * 2
	self.lifeTimer = Timer()

	local randomcheck = math.random(2)

	if randomcheck == 1 then
		self.AngularVel = self.AngularVel * 1
	else
		self.AngularVel = self.AngularVel * -1
	end
end

function Update(self)
	local Effect
	local Offset = self.Vel * (20 * TimerMan.DeltaTimeSecs)

	local trailLength = math.floor(Offset.Magnitude + 0.5)
	for i = 1, trailLength, 6 do
		Effect = CreateMOSParticle("Toxic Gas Ball " .. math.random(2), "Untitled.rte")
		if Effect then
			Effect.Pos = self.Pos - Offset * (i / trailLength) + Vector(RangeRand(-1.5, 1.5), RangeRand(-1.5, 1.5))
			Effect.Vel = self.Vel * math.random()
			Effect.Lifetime = Effect.Lifetime + math.random(200)
			MovableMan:AddParticle(Effect)
		end
	end

	if self.lifeTimer:IsPastSimMS(10000) then
		local explosion = CreateMOSRotating("Shattergun Smoke Grenade Explosion")
		explosion.Pos = self.Pos
		explosion:GibThis()
		MovableMan:AddParticle(explosion)
		self.ToDelete = true
	else
		self.ToDelete = false
		self.ToSettle = false
	end
end

function Destroy(self)
	ActivityMan:GetActivity():ReportDeath(self.Team, -1)
end
