function Create(self)
	local rand = math.random(0, 100)
	if rand < 10 then --Misfire
		local muzzleEffect = CreateAEmitter("Muzzle Flash Skaven AK Misfire", "skaven.rte")
		if muzzleEffect then
			muzzleEffect.Pos = self.Pos - (self.Vel * (20 * TimerMan.DeltaTimeSecs))
			muzzleEffect.Vel = self.Vel
			muzzleEffect.RotAngle = self.RotAngle
			muzzleEffect.Frame = math.floor(math.random(0, 3))
			MovableMan:AddParticle(muzzleEffect)
		end
		local bullet = CreateMOPixel("Skaven AK Bullet", "skaven.rte")
		if bullet then
			bullet.Pos = self.Pos - (self.Vel * (20 * TimerMan.DeltaTimeSecs))
			local randomVel = math.random(4, 12)
			bullet.Vel = Vector(randomVel * math.cos(self.RotAngle), -1 * randomVel * math.sin(self.RotAngle))
				+ self.Vel
			bullet.Team = self.Team
			bullet.IgnoresTeamHits = true
			MovableMan:AddParticle(bullet)
		end
	else --Normal Fire
		local muzzleEffect = CreateAEmitter("Muzzle Flash Skaven AK Correct", "skaven.rte")
		if muzzleEffect then
			muzzleEffect.Pos = self.Pos - (self.Vel * (20 * TimerMan.DeltaTimeSecs))
			muzzleEffect.Vel = self.Vel
			muzzleEffect.RotAngle = self.RotAngle
			MovableMan:AddParticle(muzzleEffect)
			muzzleEffect.Frame = math.floor(math.random(0, 3))
		end
		local muzzleGlow = CreateMOPixel("Skaven AK Muzzle Glow Particle", "skaven.rte")
		if muzzleGlow then
			muzzleGlow.Pos = self.Pos - (self.Vel * (20 * TimerMan.DeltaTimeSecs))
			muzzleGlow.Vel = self.Vel
			MovableMan:AddParticle(muzzleGlow)
		end
		local bullet = CreateMOPixel("Skaven AK Bullet", "skaven.rte")
		if bullet then
			bullet.Pos = self.Pos - (self.Vel * (20 * TimerMan.DeltaTimeSecs))
			bullet.Vel = Vector(80 * math.cos(self.RotAngle), -80 * math.sin(self.RotAngle)) + self.Vel
			bullet.Team = self.Team
			bullet.IgnoresTeamHits = true
			MovableMan:AddParticle(bullet)
		end
	end
	self.ToDelete = true
end
