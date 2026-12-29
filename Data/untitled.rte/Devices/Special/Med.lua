function Create(self)
	self.parent = nil
	self.target = nil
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
			not string.find(self.target.PresetName, "Robot")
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
			if self.target.Health < self.target.MaxHealth then
				if self.target.Health <= self.target.MaxHealth - 50 then
					self.target.Health = self.target.Health + 50
				else
					self.target.Health = self.target.MaxHealth
				end

				self.target:RemoveWounds(math.random(2)) -- yay for B31

				sfx = CreateAEmitter("Stimpak Inject")
				sfx.Pos = self.Pos
				MovableMan:AddParticle(sfx)

				for i = 1, MovableMan:GetMOIDCount() - 1 do
					local mo = MovableMan:GetMOFromID(i)
					if mo ~= nil then
						if mo.RootID == self.target.ID then
							fx = CreateMOPixel("Chem Glow B " .. math.random(3), "Untitled.rte")
							fx.Pos = mo.Pos + Vector(math.random(), 0):RadRotate(2 * math.pi * math.random())
							fx.Vel = mo.Vel * math.random()
							MovableMan:AddParticle(fx)
						end
					end
				end

				-- HEALTH SUCCESFULLY DEPLOYED, DELETE SELF

				self.ToDelete = true
			else
				self.target = nil
			end
		else
			self.target = nil
		end
	end
end
