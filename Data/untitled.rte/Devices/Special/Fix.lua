---- REPAIR KIT SCRIPT BELONGS TO CAVECRICKET48 ----

function Create(self)
	-- scroll through actors, find the parent

	self.curdist = 30
	for i = 1, MovableMan:GetMOIDCount() - 1 do
		local tool = MovableMan:GetMOFromID(i)

		-- parent is most likely using the wrench, duh

		if
			tool.PresetName == "Wrench"
			and tool.ClassName == "HDFirearm"
			and SceneMan:ShortestDistance(self.Pos, ToHDFirearm(tool).MuzzlePos, SceneMan.SceneWrapsX).Magnitude
				< self.curdist
		then
			local actor = MovableMan:GetMOFromID(tool.RootID)
			if MovableMan:IsActor(actor) then
				-- actor must be human

				if actor.ClassName == "AHuman" then
					-- AI can accidentally repair allies, so there is always a parent

					--if ToActor(actor):IsPlayerControlled() then -- this is not really a part of the script

					-- set the parent and the parent's firearm (which is not used in this script)

					self.parent = ToAHuman(actor)
					--self.parenttool = ToHDFirearm(tool);
				end
				break
			end
		end
	end

	local avgx = nil
	local avgy = nil
	local dist = nil
	local part = nil

	---- THANKS AGAIN TO CAVECRICKET48 FOR THE REPAIR KIT SCRIPT ----

	-- maximum amount of items to copy to the repaired actor

	self.maxcopyitems = 30
	self.sameitem = false

	-- find actors to repair

	for actor in MovableMan.Actors do
		-- parent cant repair itself

		if actor.ID ~= self.parent.ID and MovableMan:IsActor(actor) then
			-- only repair robotic allies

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

				-- if the actor is close enough, create spark particles (as seen on the bottom of the script)

				if dist < 30 then
					-- if the actor is on the parent's team, heal it

					if actor.Team == self.Team and actor.Health < actor.MaxHealth then
						if actor.Health < actor.MaxHealth - 8 then
							actor.Health = actor.Health + 8
							if math.random() >= 0.5 then
								actor:RemoveWounds(1)
							end

							-- if the actor's health is nearing to 100, repair it completely
						elseif actor.Health >= actor.MaxHealth - 8 then
							-- only AHumans and ACrabs can be completely repaired (not dropships and rockets)

							if actor.ClassName == "AHuman" or actor.ClassName == "ACrab" then
								self.actor = ToActor(actor)

								-- find out the actor's name so we can copy it

								self.actorname = self.actor:GetModuleAndPresetName()

								-- if it's AHuman, make AHuman

								if actor.ClassName == "AHuman" then
									self.repairedactor = CreateAHuman(self.actorname)

									-- the same with ACrab
								elseif actor.ClassName == "ACrab" then
									self.repairedactor = CreateACrab(self.actorname)
								end

								-- only apply AHumans (or not-ACrabs, whatever)

								if self.actor.ClassName ~= "ACrab" then
									-- find out what device the actor being repaired is holding
									local device = ToAHuman(self.actor).EquippedItem
									if device ~= nil then
										--if device.ClassName == "HDFirearm" or self.device.ClassName == "TDExplosive" or self.device.ClassName == "HeldDevice" then --SceneMan:ShortestDistance(self.Pos,ToHDFirearm(device).MuzzlePos,SceneMan.SceneWrapsX).Magnitude < self.curdistB then

										-- find out what kind of device it is, and copy it into the inventory

										if device.ClassName == "HDFirearm" then
											self.repairedactor:AddInventoryItem(
												CreateHDFirearm(device:GetModuleAndPresetName())
											)
										elseif device.ClassName == "TDExplosive" then
											self.repairedactor:AddInventoryItem(
												CreateTDExplosive(device:GetModuleAndPresetName())
											)
										elseif device.ClassName == "HeldDevice" then
											self.repairedactor:AddInventoryItem(
												CreateHeldDevice(device:GetModuleAndPresetName())
											)
										end
									end
								end

								-- something that blocks the script from making infinite items, THANKS AGAIN TO CAVECRICKET48

								self.itemblocker = CreateTDExplosive("Stone", "Ronin.rte")
								self.itemblocker.PresetName = "Repair Kit Blocker Rock"
								self.actor:AddInventoryItem(self.itemblocker)

								self.actor:GetController():SetState(Controller.WEAPON_CHANGE_PREV, true)

								-- if the parent isn't a crab, find out what items it has, and copy them

								if self.actor.ClassName ~= "ACrab" then
									for i = 1, self.maxcopyitems do
										self.potentialwep = self.actor:Inventory()
										if
											self.potentialwep ~= nil
											and self.potentialwep.PresetName ~= "Repair Kit Blocker Rock"
										then
											if self.potentialwep.ClassName == "HDFirearm" then
												self.repairedactor:AddInventoryItem(
													CreateHDFirearm(self.potentialwep:GetModuleAndPresetName())
												)
											elseif self.potentialwep.ClassName == "TDExplosive" then
												self.repairedactor:AddInventoryItem(
													CreateTDExplosive(self.potentialwep:GetModuleAndPresetName())
												)
											elseif self.potentialwep.ClassName == "HeldDevice" then
												self.repairedactor:AddInventoryItem(
													CreateHeldDevice(self.potentialwep:GetModuleAndPresetName())
												)
											end

											self.actor:SwapNextInventory(self.potentialwep, true)
										else
											break
										end
									end
								end

								-- not sure if I need this part

								if self.actor:IsPlayerControlled() == true then
									self.actorplayer = self.actor:GetController().Player
								end

								-- find out the properties of the to-repair actor and add them to the repaired actor

								self.repairedactor.HFlipped = self.actor.HFlipped
								self.repairedactor:SetAimAngle(self.actor:GetAimAngle(false))
								self.repairedactor.Pos = self.actor.Pos
								self.repairedactor.Team = self.actor.Team
								self.repairedactor.AIMode = Actor.AIMODE_SENTRY

								-- delete the old actor and make the repaired one

								self.actor.ToDelete = true
								MovableMan:AddActor(self.repairedactor)
								if self.actorplayer ~= nil then
									ActivityMan
										:GetActivity()
										:SwitchToActor(self.repairedactor, self.actorplayer, self.repairedactor.Team)
								end

								-- sfx and pretty white effects

								local sparticle = CreateAEmitter("Robot Fixed Sound")
								sparticle.Pos = self.repairedactor.Pos
								MovableMan:AddParticle(sparticle)
								self.repairedactor:FlashWhite(200)

								-- the old actor didn't die, so there should be no casualty report

								ActivityMan:GetActivity():ReportDeath(self.repairedactor.Team, -1)
							else
								-- if the actor wasn't AHuman or ACrab, just give it full health

								actor.Health = actor.MaxHealth
							end
						end

						-- if the actor wasn't on the parent's side, damage it
					elseif actor.Team ~= self.Team and actor.Health > 0 and actor.ID ~= self.parent.ID then
						-- something crashes the game when I added turning enemies into allies, so I decided not to include it

						if actor.Health <= 8 then
							actor.Health = 0
						elseif actor.Health > 8 then
							actor.Health = actor.Health - 8
						end

						if math.random() <= 1 / (0.1 * actor.Health + 1) then
							for i = 1, MovableMan:GetMOIDCount() - 1 do
								local mo = MovableMan:GetMOFromID(i)
								if mo ~= nil and mo.ClassName ~= "MOPixel" and mo.ClassName ~= "MOSParticle" then
									if mo.RootID == actor.ID and mo.ID ~= actor.ID then
										--[[
										part = CreateMOSRotating("Fixing Spark Effect");
										part.Pos = mo.Pos;
										MovableMan:AddParticle(part);
										part:GibThis();
]]
										--
										ToMOSRotating(mo):GibThis()

										if math.random() >= 1 / (0.2 * actor.Health + 1) then
											break
										end
									end
								end
							end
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

	-- delete the whole thing so we don't have to worry about it

	self.ToDelete = true
end
