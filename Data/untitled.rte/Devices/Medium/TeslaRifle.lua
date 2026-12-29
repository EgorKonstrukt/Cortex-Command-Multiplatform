function Create(self)
	self.Vel = Vector(0, 0)

	local negativeNum = 1
	if self.HFlipped == true then
		negativeNum = -1
	end

	local initPos = self.Pos
	local oldPos = initPos
	local newPos = Vector(0, 0)

	for i = 1, (260 + (math.random() * 60)) do
		local angleOffset = math.random(-10, 10) / 10
		local branch = math.random(1, 100)
		local glow = CreateMOPixel("Tesla Rifle Glow 10")
		local glow2 = CreateMOPixel("Tesla Rifle Glow 30 Short " .. math.random(3))

		posVector = Vector(2 * negativeNum, 0):RadRotate(self.RotAngle + angleOffset)
		newPos = newPos + posVector
		glow.Pos = initPos + newPos
		glow2.Pos = initPos + newPos
		glow.Vel = Vector(0, 0)
		glow2.Vel = Vector(0, 0)
		local endPos = Vector(0, 0)
		if i > 2 then
			local randomRay = SceneMan:CastMORay(oldPos, posVector, glow.ID, self.Team, 0, false, 0)
			endPos = SceneMan:GetLastRayHitPos()
			local trueLength = SceneMan:ShortestDistance(oldPos, endPos, true).Magnitude
			if trueLength < posVector.Magnitude then
				local impact = CreateAEmitter("Tesla Rifle Impact 1")
				impact.Pos = endPos
				impact.Vel = Vector(0, 0)
				impact.HFlipped = self.HFlipped
				impact.RotAngle = self.RotAngle
				impact.Team = self.Team
				impact.IgnoresTeamHits = true
				MovableMan:AddMO(impact)

				break
			end
		end
		MovableMan:AddMO(glow)
		MovableMan:AddMO(glow2)
		if branch == 100 then
			local branchangle = self.RotAngle + angleOffset
			local branchinitPos = glow.Pos
			local brancholdPos = glow.Pos
			local branchnewPos = Vector(0, 0)
			for i = 1, 8 + math.random(4) do
				local branchangleOffset = math.random(-10, 10) / 10
				local branchglow = CreateMOPixel("Tesla Rifle Glow 10")
				local branchglow2 = CreateMOPixel("Tesla Rifle Glow 30 Short " .. math.random(3))
				local branchposVector = Vector(2 * negativeNum, 0):RadRotate(branchangle + branchangleOffset)
				branchnewPos = branchnewPos + branchposVector
				branchglow.Pos = branchinitPos + branchnewPos
				branchglow2.Pos = branchinitPos + branchnewPos
				branchglow.Vel = Vector(0, 0)
				branchglow2.Vel = Vector(0, 0)
				local branchendPos = Vector(0, 0)
				if i > 0 then
					local branchrandomRay = SceneMan:CastMORay(
						brancholdPos,
						branchposVector,
						branchglow.ID,
						self.Team,
						0,
						false,
						0
					)
					branchendPos = SceneMan:GetLastRayHitPos()
					local branchtrueLength = SceneMan:ShortestDistance(brancholdPos, branchendPos, true).Magnitude
				end
				MovableMan:AddMO(branchglow)
				MovableMan:AddMO(branchglow2)
				brancholdPos = branchglow.Pos
			end
		end
		oldPos = glow.Pos
	end

	self.ToDelete = true
end
