function Create(self)
	local Offset = self.Vel * (20 * TimerMan.DeltaTimeSecs)
	local angleSpread = math.rad(4)
	local minDist = 40
	local maxDist = 100
	local lastDist = 0
	local lastPos = self.Pos - Offset
	local finalPos = nil
	for i = 0, 13 do
		--Get the next segment
		local angle = self.RotAngle + ((math.random() * 2 * angleSpread) - angleSpread)
		local dist = math.random(minDist, maxDist) + lastDist
		local nextPos = self.Pos - Offset + Vector(dist, 0):RadRotate(angle)
		if SceneMan.SceneWrapsX == true then
			if nextPos.X > SceneMan.SceneWidth then
				nextPos = Vector(nextPos.X - SceneMan.SceneWidth, nextPos.Y)
			elseif nextPos.X < 0 then
				nextPos = Vector(SceneMan.SceneWidth + nextPos.X, nextPos.Y)
			end
		end

		--[[local particle = CreateMOPixel("Warp Lightning Trail 100", "skaven.rte")
		particle.Pos = nextPos;
		particle.Vel = Vector(0,0);
		MovableMan:AddParticle(particle);]]

		local LOSout = CheckLOS(self, lastPos, nextPos, 4)
		--print(LOSout);
		if LOSout ~= nil then
			finalPos = LOSout
			DrawLightningBolt(lastPos, finalPos, 4)
			break
		else
			DrawLightningBolt(lastPos, nextPos, 4)
		end
		lastPos = nextPos
		lastDist = dist
	end
	if finalPos ~= nil then
		--Kaboom!
		Effect = CreateMOSRotating("Warp Lightning Explosion", "skaven.rte")
		if Effect then
			Effect.Pos = finalPos
			Effect.Vel = Vector(0, 0)
			Effect:GibThis()
			MovableMan:AddParticle(Effect)
		end
	end
	self.ToDelete = true
end

function DrawLightningBolt(startPos, endPos, interval)
	local route = SceneMan:ShortestDistance(startPos, endPos, true)
	local dots = math.floor(route.Magnitude / interval)
	local segment = Vector(route.Magnitude / dots, 0):AbsRotateTo(route)
	local nextPos = startPos
	for i = 1, dots do
		local rand = math.random(1, 100)
		local particle = nil
		if rand > 80 then
			particle = CreateMOPixel("Warp Lightning Trail 100", "skaven.rte")
		elseif rand > 60 then
			particle = CreateMOPixel("Warp Lightning Trail 80", "skaven.rte")
		else --elseif rand > 40 then
			particle = CreateMOPixel("Warp Lightning Trail 60", "skaven.rte")
		end--[[
		elseif rand > 20 then
			particle = CreateMOPixel("Warp Lightning Trail 40", "skaven.rte");	
		else
			particle = CreateMOPixel("Warp Lightning Trail 20", "skaven.rte");			
		end]]
		if particle then
			particle.Pos = nextPos
			particle.Vel = Vector(0, 0)
			MovableMan:AddParticle(particle)
		end
		nextPos = nextPos + segment
	end
end

function CheckLOS(seeker, startPos, endPos, precision)
	local route = SceneMan:ShortestDistance(startPos, endPos, true)
	local dots = math.floor(route.Magnitude / precision)
	local segment = Vector(route.Magnitude / dots, 0):AbsRotateTo(route)
	local checkPos = startPos
	for i = 1, dots do
		local terrCheck = SceneMan:GetTerrMatter(checkPos.X, checkPos.Y)
		if terrCheck ~= 0 and terrCheck ~= rte.GrassID then
			return checkPos - segment
		end
		if terrCheck == 0 or terrCheck == rte.GrassID then
			local moCheck = SceneMan:GetMOIDPixel(checkPos.X, checkPos.Y)
			if moCheck ~= 255 then
				local actor = MovableMan:GetMOFromID(MovableMan:GetMOFromID(moCheck).RootID)
				if actor.Team ~= seeker.Team then
					return checkPos - segment
				end
			end
		end
		checkPos = checkPos + segment
		if checkPos.X > SceneMan.SceneWidth then
			checkPos = Vector(checkPos.X - SceneMan.SceneWidth, checkPos.Y)
		elseif checkPos.X < 0 then
			checkPos = Vector(SceneMan.SceneWidth + checkPos.X, checkPos.Y)
		end
	end
	return nil
end
