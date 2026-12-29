---- REPAIR KIT SCRIPT BELONGS TO CAVECRICKET48 ----

function Create(self)
	self.curdist = 20
	for i = 1, MovableMan:GetMOIDCount() - 1 do
		local tool = MovableMan:GetMOFromID(i)

		if
			tool.PresetName == "Wrench"
			and tool.ClassName == "HDFirearm"
			and SceneMan:ShortestDistance(self.Pos, ToHDFirearm(tool).MuzzlePos, SceneMan.SceneWrapsX).Magnitude
				< self.curdist
		then
			local actor = MovableMan:GetMOFromID(tool.RootID)
			if MovableMan:IsActor(actor) then
				if actor.ClassName == "AHuman" then
					self.parent = ToAHuman(actor)
				end
				break
			end
		end
	end

	local avgx = nil
	local avgy = nil
	local dist = nil
	local part = nil

	for actor in MovableMan.Actors do
		if actor.ID ~= self.parent.ID and MovableMan:IsActor(actor) then
			if
				string.find(actor.PresetName, "Robot")
				or string.find(actor.PresetName, "Drone")
				or string.find(actor.PresetName, "Actors - Turret")
				or string.find(actor.PresetName, "Mech")
				or string.find(actor.PresetName, "Dummy")
				or string.find(actor.PresetName, "Dreadnought")
				or string.find(actor.PresetName, "Whitebot")
				or string.find(actor.PresetName, "Patchbot")
				or actor.PresetName == "Techion Silver Man"
				or actor.PresetName == "Blast Runner"
				or string.find(actor.PresetName, "UA-")
				or actor.ClassName == "ACDropShip"
				or actor.ClassName == "ACRocket"
			then
				avgx = actor.Pos.X - self.Pos.X
				avgy = actor.Pos.Y - self.Pos.Y
				dist = math.sqrt(avgx ^ 2 + avgy ^ 2)

				if dist < 30 then
					if actor.Team == self.Team then --self.parent.Team
						if actor.Health < 92 then
							actor.Health = actor.Health + 8
						elseif actor.Health >= 92 and actor.Health < 100 then
							actor.Health = 100
						end

						actor:RemoveWounds(math.random(1))
					elseif actor.Team ~= self.parent.Team and actor.Health > 0 and actor.ID ~= self.parent.ID then
						--if math.random() <= 1/(0.1*actor.Health+1) then
						for i = 1, MovableMan:GetMOIDCount() - 1 do
							local mo = MovableMan:GetMOFromID(i)
							if mo ~= nil then
								if mo.RootID == actor.ID and mo.ID ~= actor.ID then
									mo:GibThis()
								end
							end
						end
						--end

						if actor.Health <= 8 then
							--actor.Health = 0;
						elseif actor.Health > 8 then
							actor.Health = actor.Health - 8
						end
					end
					part = CreateMOSRotating("Fixing Spark Effect")
					part.Pos = self.Pos
					MovableMan:AddParticle(part)
					part:GibThis()
				end
			end
		end
	end

	self.ToDelete = true
end
