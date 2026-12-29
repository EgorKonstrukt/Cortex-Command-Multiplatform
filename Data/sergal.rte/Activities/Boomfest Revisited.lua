package.loaded.Constants = nil
require("Constants")

function BoomfestRevisited:StartActivity()
	AudioMan:PlayMusic("sergal.rte/Phobia_2.ogg", -1, AudioMan.MusicVolume)
	-- Check if we already have a brain assigned
	for player = Activity.PLAYER_1, Activity.MAXPLAYERCOUNT - 1 do
		if self:PlayerActive(player) and self:PlayerHuman(player) then
			if not self:GetPlayerBrain(player) then
				local foundBrain = MovableMan:GetUnassignedBrain(self:GetTeamOfPlayer(player))
				-- If we can't find an unassigned brain in the scene to give the player, then force to go into editing mode to place one
				if not foundBrain then
					if self.Difficulty <= GameActivity.CAKEDIFFICULTY then
						foundBrain = CreateAHuman("Commando", "sergal.rte")
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Fireworks Launcher"))
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Offhand Fireworks Launcher"))
					elseif self.Difficulty <= GameActivity.EASYDIFFICULTY then
						foundBrain = CreateAHuman("Guardian", "sergal.rte")
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Fireworks Launcher"))
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Offhand Fireworks Launcher"))
					elseif self.Difficulty <= GameActivity.MEDIUMDIFFICULTY then
						foundBrain = CreateAHuman("Warrior", "sergal.rte")
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Fireworks Launcher"))
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Offhand Fireworks Launcher"))
					elseif self.Difficulty <= GameActivity.HARDDIFFICULTY then
						foundBrain = CreateAHuman("Scout", "sergal.rte")
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/Sergal Small Launcher"))
					elseif self.Difficulty <= GameActivity.NUTSDIFFICULTY then
						foundBrain = CreateAHuman("Soldier", "sergal.rte")
						foundBrain:AddInventoryItem(CreateHDFirearm("sergal.rte/SpecialLauncher"))
					elseif self.Difficulty <= GameActivity.MAXDIFFICULTY then
						foundBrain = CreateAHuman("Medic", "sergal.rte")
					end
					foundBrain.Pos = SceneMan:MovePointToGround(Vector(math.random(0, SceneMan.SceneWidth), 0), 0, 0)
						+ Vector(0, -50)
					foundBrain.Team = self:GetTeamOfPlayer(player)
					MovableMan:AddActor(foundBrain)
					-- Set the found brain to be the selected actor at start
					self:SetPlayerBrain(foundBrain, player)
					self:SwitchToActor(foundBrain, player, self:GetTeamOfPlayer(player))
					self:SetLandingZone(self:GetPlayerBrain(player).Pos, player)
					-- Set the observation target to the brain, so that if/when it dies, the view flies to it in observation mode
					self:SetObservationTarget(self:GetPlayerBrain(player).Pos, player)
				else
					-- Set the found brain to be the selected actor at start
					self:SetPlayerBrain(foundBrain, player)
					self:SwitchToActor(foundBrain, player, self:GetTeamOfPlayer(player))
					self:SetLandingZone(self:GetPlayerBrain(player).Pos, player)
					-- Set the observation target to the brain, so that if/when it dies, the view flies to it in observation mode
					self:SetObservationTarget(self:GetPlayerBrain(player).Pos, player)
				end
			end
		end
	end

	-- Select a tech for the CPU player
	self.CPUTechName = ({ "Browncoats", "Coalition", "Dummy", "Imperatus", "Ronin", "Techion" })[math.ceil(
		math.random() * #{ "Browncoats", "Coalition", "Dummy", "Imperatus", "Ronin", "Techion" }
	)]
	self.ESpawnTimer = Timer()
	self.LZ = SceneMan.Scene:GetArea("LZ Team 1")
	self.EnemyLZ = SceneMan.Scene:GetArea("LZ All")
	self.SurvivalTimer = Timer()

	if self.Difficulty <= GameActivity.CAKEDIFFICULTY then
		self.TimeLimit = 2 * 60000 + 5000
		self.timeDisplay = "two minutes"
		self.BaseSpawnTime = 6000
		self.RandomSpawnTime = 8000
	elseif self.Difficulty <= GameActivity.EASYDIFFICULTY then
		self.TimeLimit = 2 * 60000 + 5000
		self.timeDisplay = "two minutes"
		self.BaseSpawnTime = 5500
		self.RandomSpawnTime = 7000
	elseif self.Difficulty <= GameActivity.MEDIUMDIFFICULTY then
		self.TimeLimit = 2 * 60000 + 5000
		self.timeDisplay = "two minutes"
		self.BaseSpawnTime = 5000
		self.RandomSpawnTime = 6000
	elseif self.Difficulty <= GameActivity.HARDDIFFICULTY then
		self.TimeLimit = 3 * 60000 + 5000
		self.timeDisplay = "three minutes"
		self.BaseSpawnTime = 4500
		self.RandomSpawnTime = 5000
	elseif self.Difficulty <= GameActivity.NUTSDIFFICULTY then
		self.TimeLimit = 5 * 60000 + 5000
		self.timeDisplay = "five minutes"
		self.BaseSpawnTime = 4000
		self.RandomSpawnTime = 4500
	elseif self.Difficulty <= GameActivity.MAXDIFFICULTY then
		self.TimeLimit = 10 * 60000 + 5000
		self.timeDisplay = "ten minutes"
		self.BaseSpawnTime = 3500
		self.RandomSpawnTime = 4000
	end

	self.StartTimer = Timer()
	ActivityMan:GetActivity():SetTeamFunds(0, Activity.TEAM_1)
	ActivityMan:GetActivity():SetTeamFunds(0, Activity.TEAM_2)
	ActivityMan:GetActivity():SetTeamFunds(0, Activity.TEAM_3)
	ActivityMan:GetActivity():SetTeamFunds(0, Activity.TEAM_4)

	-- CPU Funds are unlimited
	self:SetTeamFunds(1000000, self.CPUTeam)

	self.TimeLeft = 500
end

function BoomfestRevisited:UpdateActivity()
	if self.ActivityState ~= Activity.OVER then
		ActivityMan:GetActivity():SetTeamFunds(0, 0)
		for player = Activity.PLAYER_1, Activity.MAXPLAYERCOUNT - 1 do
			if self:PlayerActive(player) and self:PlayerHuman(player) then
				--Display messages.
				if self.StartTimer:IsPastSimMS(3000) then
					FrameMan:SetScreenText(
						math.floor(self.SurvivalTimer:LeftTillSimMS(self.TimeLimit) / 1000) .. " seconds left",
						player,
						0,
						1000,
						false
					)
				else
					FrameMan:SetScreenText("Survive for " .. self.timeDisplay .. "!", player, 333, 5000, true)
				end

				-- The current player's team
				local team = self:GetTeamOfPlayer(player)
				-- Check if any player's brain is dead
				if not MovableMan:IsActor(self:GetPlayerBrain(player)) then
					self:SetPlayerBrain(nil, player)
					self:ResetMessageTimer(player)
					FrameMan:ClearScreenText(player)
					FrameMan:SetScreenText("Your brain has been destroyed!", player, 333, -1, false)
					-- Now see if all brains of self player's team are dead, and if so, end the game
					if not MovableMan:GetFirstBrainActor(team) then
						self.WinnerTeam = self:OtherTeam(team)
						ActivityMan:EndActivity()
					end
				else
					self.HuntPlayer = player
				end

				--Check if the player has won.
				if self.SurvivalTimer:IsPastSimMS(self.TimeLimit) then
					self:ResetMessageTimer(player)
					FrameMan:ClearScreenText(player)
					FrameMan:SetScreenText("You survived!", player, 333, -1, false)

					self.WinnerTeam = player

					--Kill all enemies.
					for actor in MovableMan.Actors do
						if actor.Team ~= self.WinnerTeam then
							actor.Health = 0
						end
					end

					ActivityMan:EndActivity()
				end
			end
		end

		--Spawn the AI.
		if
			self.CPUTeam ~= Activity.NOTEAM
			and self.ESpawnTimer:LeftTillSimMS(self.TimeLeft) <= 0
			and MovableMan:GetMOIDCount() <= rte.MOIDCountMax
		then
			local ship, actorsInCargo

			if PosRand() < 0.5 then
				-- Set up the ship to deliver this stuff
				ship = RandomACDropShip("Any", self.CPUTechName)
				-- If we can't afford this dropship, then try a rocket instead
				if ship:GetTotalValue(0, 3) > self:GetTeamFunds(self.CPUTeam) then
					DeleteEntity(ship)
					ship = RandomACRocket("Any", self.CPUTechName)
				end
				actorsInCargo = 3
			else
				ship = RandomACRocket("Any", self.CPUTechName)
				actorsInCargo = math.min(3, 2)
			end

			ship.Team = self.CPUTeam

			-- The max allowed weight of this craft plus cargo
			local craftMaxMass = ship.MaxInventoryMass + ship.Mass
			if craftMaxMass < 0 then
				craftMaxMass = math.huge
			elseif craftMaxMass < 1 then
				craftMaxMass = ship.Mass + 400 -- MaxMass not defined
			end

			-- Set the ship up with a cargo of a few armed and equipped actors
			for i = 1, actorsInCargo do
				-- Get any Actor from the CPU's native tech
				local passenger = RandomAHuman("Any", self.CPUTechName)
				passenger:AddInventoryItem(CreateHDFirearm("SpecialLauncher", "sergal.rte"))
				passenger:AddInventoryItem(CreateHDFirearm("Fireworks Launcher", "sergal.rte"))

				-- Set AI mode and team so it knows who and what to fight for!
				passenger.AIMode = Actor.AIMODE_BRAINHUNT
				passenger.Team = self.CPUTeam

				-- Check that we can afford to buy and to carry the weight of this passenger
				if
					(ship:GetTotalValue(0, 3) + passenger:GetTotalValue(0, 3)) <= self:GetTeamFunds(self.CPUTeam)
					and (ship.Mass + passenger.Mass) <= craftMaxMass
				then
					-- Yes we can; so add it to the cargo hold
					ship:AddInventoryItem(passenger)
					passenger = nil
				else
					-- Nope; just delete the nixed passenger and stop adding new ones
					-- This doesn't need to be explicitly deleted here, teh garbage collection would do it eventually..
					-- but since we're so sure we don't need it, might as well go ahead and do it here right away
					DeleteEntity(passenger)
					passenger = nil

					if i < 2 then -- Don't deliver empty craft
						DeleteEntity(ship)
						ship = nil
					end

					break
				end
			end

			if ship then
				-- Set the spawn point of the ship from orbit
				if self.playertally == 1 then
					for i = 1, #self.playerlist do
						if self.playerlist[i] == true then
							local sceneChunk = SceneMan.SceneWidth / 3
							local checkPos = self:GetPlayerBrain(i - 1).Pos.X
								+ (SceneMan.SceneWidth / 2)
								+ ((sceneChunk / 2) - (math.random() * sceneChunk))
							if checkPos > SceneMan.SceneWidth then
								checkPos = checkPos - SceneMan.SceneWidth
							elseif checkPos < 0 then
								checkPos = SceneMan.SceneWidth + checkPos
							end
							ship.Pos = Vector(checkPos, -50)
							break
						end
					end
				else
					if SceneMan.SceneWrapsX then
						ship.Pos = Vector(math.random() * SceneMan.SceneWidth, -50)
					else
						ship.Pos = Vector(RangeRand(100, SceneMan.SceneWidth - 100), -50)
					end
				end

				-- Double-check if the computer can afford this ship and cargo, then subtract the total value from the team's funds
				local shipValue = ship:GetTotalValue(0, 3)
				if shipValue <= self:GetTeamFunds(self.CPUTeam) then
					-- Subtract the total value of the ship+cargo from the CPU team's funds
					self:ChangeTeamFunds(-shipValue, self.CPUTeam)
					-- Spawn the ship onto the scene
					MovableMan:AddActor(ship)
				else
					-- The ship and its contents is deleted if it can't be afforded
					-- This doesn't need to be explicitly deleted here, teh garbage collection would do it eventually..
					-- but since we're so sure we don't need it, might as well go ahead and do it here right away
					DeleteEntity(ship)
					ship = nil
				end
			end

			self.ESpawnTimer:Reset()
			self.TimeLeft = (self.BaseSpawnTime + math.random(self.RandomSpawnTime) * rte.SpawnIntervalScale)
		end
	end
end
