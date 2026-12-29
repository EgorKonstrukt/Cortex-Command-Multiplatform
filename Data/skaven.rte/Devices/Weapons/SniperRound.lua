function Create(self)
	local Effect
	local Offset = self.Vel * (20 * TimerMan.DeltaTimeSecs) -- the effect will be created the next frame so move it one frame backwards towards the barrel

	-- bullets
	for i = 1, 16 do
		Effect = CreateMOPixel("Skaven Sniper Particle", "skaven.rte")
		if Effect then
			Effect.Vel = self.Vel
			Effect.Pos = self.Pos + Offset * 0.25 -- place the MOPixels in front of the MOSRotating
			Effect.Team = self.Team
			Effect.IgnoresTeamHits = true
			MovableMan:AddParticle(Effect)
		end
	end
end

function Update(self)
	local Effect
	local Offset = self.Vel * (20 * TimerMan.DeltaTimeSecs) -- the effect will be created the next frame so move it one frame backwards towards the barrel

	-- smoke trail
	local trailLength = math.floor(Offset.Magnitude + 0.5)
	for i = 1, trailLength, 6 do
		if math.random(0, 100) < 20 then
			Effect = CreateMOPixel("Skaven Sniper Trail Particle", "skaven.rte")
			if Effect then
				Effect.Pos = self.Pos - Offset * (i / trailLength) + Vector(RangeRand(-2, 2), RangeRand(-2, 2))
				Effect.Vel = Vector(0, math.random(0, 3)):RadRotate(math.random(0, 6.3))
				MovableMan:AddParticle(Effect)
			end
		end
	end
end
