function Create(self)
	self.parent = nil
	self.target = nil
	self.limit = 3 -- max chems at once
end

function Update(self)
	if self:IsActivated() and self.Magazine ~= nil and self.Magazine.RoundCount ~= 0 then
		check = MovableMan:GetMOFromID(self.RootID)
		if check ~= nil and MovableMan:IsActor(check) then
			self.parent = ToActor(check)
		end

		local curdist = 50
		for actor in MovableMan.Actors do
			vec = SceneMan:ShortestDistance(self.MuzzlePos, actor.Pos, SceneMan.SceneWrapsX)
			local dist = vec.Magnitude
			if dist < curdist and actor.Team == self.Team then
				curdist = dist
				self.target = ToActor(actor)
			end
		end

		if self.target == nil then
			self.target = ToActor(self.parent)
		else
			self.Magazine.RoundCount = 0
			self:Reload()
		end
	end

	if self.target then
		if
			self.target:GetNumberValue("Chem Buff") < self.limit
			and not string.find(self.target.PresetName, "Robot")
			and not string.find(self.target.PresetName, "Drone")
			and not string.find(self.target.PresetName, "Actors - Turret")
			and not string.find(self.target.PresetName, "Mech")
			and not string.find(self.target.PresetName, "Dummy")
			and not string.find(self.target.PresetName, "Dreadnought")
			and not string.find(self.target.PresetName, "Whitebot")
			and not string.find(self.target.PresetName, "Patchbot")
			and not string.find(self.target.PresetName, "UA-")
			and self.target.PresetName ~= "Techion Silver Man"
			and self.target.PresetName ~= "Blast Runner"
			and self.target.ClassName ~= "ACDropShip"
			and self.target.ClassName ~= "ACRocket"
			and self.target.ClassName ~= "ADoor"
		then
			sfx = CreateAEmitter("Psycho Inject")
			sfx.Pos = self.Pos
			MovableMan:AddParticle(sfx)

			part = CreateMOSRotating("Psycho Effect", "Untitled.rte")
			part.Pos = self.target.Pos
			part.Sharpness = self.target.ID
			MovableMan:AddParticle(part)

			-- BUFF SUCCESFULLY DEPLOYED, DELETE SELF

			self.ToDelete = true
		else
			self.target = nil
		end
	end
end
