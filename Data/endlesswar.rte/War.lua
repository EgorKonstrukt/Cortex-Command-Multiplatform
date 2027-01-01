------------------------------
------------------------------
-- Game API hooks
------------------------------
------------------------------

function War:StartActivity(isNewGame)
	print("START ACTIVITY!")

	-- DEBUG MODE: Allows some special stuff for testing
	self.Debug = false

	self.SaveLoadHandler = require("Activities/Utility/SaveLoadHandler");
	self.SaveLoadHandler:Initialize(self.Debug);

	if isNewGame then
		War:ActivitySetup()
	else
		War:ResumeLoadedGame()
	end
end

function War:PauseActivity(pause)
	-- print("PAUSE! -- SkirmishDefense:PauseActivity()!")
end

function War:EndActivity()
	-- print("END! -- SkirmishDefense:EndActivity()!")
end

function War:UpdateActivity()
	-- tracy.ZoneBegin("UpdateActivity")
	if self.ActivityState ~= Activity.OVER and self.ActivityState ~= Activity.EDITING then
		-- This /shouldn't/ happen given individual team limits...
		-- ...but sometimes particles and items don't get cleaned up properly, so we'll do it ourselves
		if MovableMan:GetMOIDCount() > self.MOIDLimit / 3 and self.CleanupTimer:IsPastSimMS(tonumber(self.Config.MinTimeBetweenCleanup)) then
			-- Settle all dropped items
			-- for item in MovableMan.Items do
			-- 	item.ToSettle = true
			-- end
			-- Settle all particles
			for particle in MovableMan.Particles do
				particle.ToSettle = true
			end

			self.CleanupTimer:Reset()
		end

		War:CaptureZoneHandler()
		War:ObjectiveMarkerHandler()
		War:WaveHandler()
		War:BrainHandler()
		War:ScreenTextHandler()
		if self.Config.DoEvents == "Yes" then
			War:GameEventHandler()
		end
		War:IntervalUpdateHandler()
		War:MapHandler()
		War:DebugViewHandler()
	end
	-- tracy.ZoneEnd("UpdateActivity")
end

function War:OnSave()
	self.SaveLoadHandler:SaveTableAsString("GameState", self.GameState);
end



------------------------------
------------------------------
-- Setup functions
------------------------------
------------------------------

function War:ActivitySetup()
	-- tracy.ZoneBegin("ActivitySetup")
	War:SetupConfig()
	War:SetupConstants()
	War:SetupGameState()
	War:SetupControls()
	War:SetupTeams()
	War:SetupDifficulty()
	War:SetupFactionTechs()
	War:SetupScene()
	War:SetupMap()
	War:SetupCraftDeploymentAreas()

	-- MusicMan:PlayDynamicSong("Generic Battle Music");

	-- Create the first capture zone
	self.GameState.CaptureZone = War:SetupNewCaptureZone()

	-- Queue up the first wave for each team
	for _, team in pairs(self.GameState.ActiveTeams) do
		War:PrepareUpcomingWave(team, true)
	end
	-- tracy.ZoneEnd("ActivitySetup")
end

function War:ResumeLoadedGame()
	self.GameState = self.SaveLoadHandler:ReadSavedStringAsTable("GameState");

	War:SetupConfig()
	War:SetupConstants()
	War:SetupControls()
	War:SetupDifficulty()
	War:SetupFactionTechs()
	War:SetupMap()
	War:SetupCraftDeploymentAreas()

	-- Add pie slices to observer brains
	for _, brain in pairs(self.GameState.ObserverBrains) do
		for _, pieSlice in pairs(self.ControlPieSlices) do
			brain.PieMenu:AddPieSlice(pieSlice:Clone(), brain)
		end
	end
end

function War:SetupConfig()
	War:DebugOnlyPrint("Loading configuration file...")
	dofile(self.ModuleName .. "/Lib_Config.lua")

	local settingsFile = "Settings.cfg"
	if self.PresetName:find("Basic") ~= nil then
		settingsFile = "SettingsBasic.cfg"
	end

	self.Config = CF_ReadConfigFile(self.ModuleName, settingsFile)
	War:DebugOnlyPrint("Config file " .. settingsFile .. " loaded.")
end

function War:SetupConstants()
	-- Activity State Variables
	self.MOIDLimit = tonumber(self.Config.MOIDLimit)
	self.MaxUnitValuePerTeam = tonumber(self.Config.MaxUnitValuePerTeam) -- Max gold value of all units per team, to stop OP factions from totally dominating

	self.CaptureZoneDiameter = 150

	self.IntervalUpdateTimer = Timer()
	self.IntervalUpdateTime = 500

	self.Map = {} -- Contains valid objective and landing zones
	self.MapUpdateIndex = 1 -- Current index for updating map locations
	self.MapUpdatesPerFrame = 10 -- How many map locations to update per frame
	self.MapBaseGridSize = 15 -- ideal grid size

	self.CraftDeploymentAreas = {} -- Keeps track of places we can deploy a craft
	self.CraftDeploymentAreaSpacing = 10
	self.CraftDeploymentAreaUpdateIndex = 1
	self.CraftDeploymentAreaUpdatesPerFrame = 5

	-- Timer for activity cleanup
	self.CleanupTimer = Timer()
end

function War:SetupGameState()
	self.GameState = {}

	self.GameState.NumTeams = 0
	self.GameState.NumPlayers = 0
	self.GameState.ActiveTeams = {}
	self.GameState.ActivePlayers = {}
	self.GameState.ObserverBrains = {}

	self.GameState.TeamPoints = {}
	self.GameState.CachedRelativePower = War:AllTeamsRelativePower()
	self.GameState.CachedTeamGoldValues = War:AllTeamsGoldValue()

	self.GameState.UpcomingWaves = {}
	self.GameState.NextTeamReinforcingIndex = 0
	self.GameState.PreviousWavePos = Vector(0, 0)

	self.GameState.CaptureZone = nil

	self.GameState.Events = {
		BaseEventTime = tonumber(self.Config.EventBaseTime),
		EventTimeVariation = tonumber(self.Config.EventRandomVariation),
		NextEventTimer = Timer(),
		NextEventTime = tonumber(self.Config.EventBaseTime) + (math.random(tonumber(self.Config.EventRandomVariation)) - tonumber(self.Config.EventRandomVariation) / 2),
		OngoingEventCountdown = Timer(),
		OngoingEventCountdownTime = 0,
		OngoingEventTimer = Timer(),
		OngoingEventTime = 0,
		OngoingEventType = "",
		EventPos = Vector(0, 0),
		BombTimer = Timer(),
		BombTime = 0,
		BombWidth = math.min(800, SceneMan.SceneWidth / 3),
		BombQueue = {}
	}

	-- Initial activity start message
	self.GameState.StartTimer = Timer()
	self.GameState.StartTime = 30000 -- 30 seconds
end

function War:SetupControls()
	-- Custom controls
	self.Controls = {
		HideHUD = {
			Value = {},
			Description = "Toggle HUD visibility",
			Icon = "Screen"
		}
	}

	for _, control in pairs(self.Controls) do
		for _, player in pairs(self.GameState.ActivePlayers) do
			control.Value[player] = false
		end
	end

	-- Debug mode controls for testing
	if self.Debug then
		-- Immediately spawn next reinforcement wave
		self.Controls.DebugSpawnWave = {
			IsDebug = true,
			Value = false,
			Description = "Deploy next reinforcement wave",
			Icon = "DebugLand"
		}

		self.Controls.DebugStartNextEvent = {
			IsDebug = true,
			Value = false,
			Description = "Start next event",
			Icon = "DebugSpeed"
		}

		self.Controls.DebugShowMap = {
			IsDebug = true,
			Value = false,
			Description = "Show valid objective and landing zones on map",
			Icon = "Debug"
		}
	end

	-- Settings pie menu setup
	self.ControlPieSlices = {}
	for controlKey, control in pairs(self.Controls) do
		local pieSlice = CreatePieSlice(control.Icon, "endlesswar.rte")

		if pieSlice ~= nil then
			pieSlice.PresetName = controlKey
			pieSlice.Description = control.Description
			pieSlice.Type = PieSlice.NoType
			pieSlice.Direction = Directions.Right
			if control.IsDebug then
				pieSlice.Direction = Directions.Left
			end
			pieSlice.ScriptPath = "endlesswar.rte/War.lua"
			pieSlice.FunctionName = "WarPieSliceActivation"

			table.insert(self.ControlPieSlices, pieSlice)
		end
	end
end

function War:SetupTeams()
	for team = 0, 3 do
		if self:IsHumanTeam(team) or self:TeamIsCPU(team) then
			self.GameState.ActiveTeams[self.GameState.NumTeams] = team
			self.GameState.NumTeams = self.GameState.NumTeams + 1
		end
	end

	for player = 0, 3 do
		if self:PlayerHuman(player) then
			self.GameState.ActivePlayers[self.GameState.NumPlayers] = player
			self.GameState.NumPlayers = self.GameState.NumPlayers + 1
		end
	end

	print("Number of teams: " .. self.GameState.NumTeams)
	print("Number of players: " .. self.GameState.NumPlayers)

	local brainpos = Vector(math.random() * SceneMan.SceneWidth, SceneMan.SceneHeight - 100)
	-- Set up teams
	for index = 0, self.GameState.NumTeams - 1 do
		local team = self.GameState.ActiveTeams[index]
		-- Set up team points
		self.GameState.TeamPoints[team] = 0
		print("Team " .. team + 1 .. " Tech: " .. self:GetTeamTech(team))
	end

	-- Set up brains for each player
	for index = 0, self.GameState.NumPlayers - 1 do
		-- Set up observer brains
		local player = self.GameState.ActivePlayers[index]
		local brain = CreateActor("Observer Brain", "endlesswar.rte")
		brain.Pos = brainpos
		self:SetPlayerBrain(brain, player)
		brain.Team = self:GetTeamOfPlayer(player)
		brain.AIMode = Actor.AIMODE_SENTRY
		brain:AddToGroup("Brains")
		MovableMan:AddActor(brain)

		-- Add pie slices
		for _, pieSlice in pairs(self.ControlPieSlices) do
			brain.PieMenu:AddPieSlice(pieSlice:Clone(), brain)
		end

		table.insert(self.GameState.ObserverBrains, brain)
	end

	-- Set up brains for AI teams
	for index = 0, self.GameState.NumTeams - 1 do
		local team = self.GameState.ActiveTeams[index]
		if self:TeamIsCPU(team) then
			local brain = CreateActor("Observer Brain", "endlesswar.rte")
			brain.Pos = brainpos
			brain.Team = team
			brain.AIMode = Actor.AIMODE_SENTRY
			brain:AddToGroup("Brains")
			MovableMan:AddActor(brain)

			table.insert(self.GameState.ObserverBrains, brain)
		end
	end
end

function War:SetupDifficulty()
	-- Give teams money to play with
	self:SetTeamFunds(1000000, Activity.TEAM_1)
	self:SetTeamFunds(1000000, Activity.TEAM_2)
	self:SetTeamFunds(1000000, Activity.TEAM_3)
	self:SetTeamFunds(1000000, Activity.TEAM_4)

	-- Wave timers based on Clairvoire War mod
	self.BaseSpawnTime = tonumber(self.Config.WaveBaseSpawnTime)
	self.RandomSpawnVariation = tonumber(self.Config.WaveRandomVariation)

	-- Base wave budgets on difficulty
	if self.Difficulty <= GameActivity.CAKEDIFFICULTY then
		self.BaseWaveFunds = 750
	elseif self.Difficulty <= GameActivity.EASYDIFFICULTY then
		self.BaseWaveFunds = 1200
	elseif self.Difficulty <= GameActivity.MEDIUMDIFFICULTY then
		self.BaseWaveFunds = 1500
	elseif self.Difficulty <= GameActivity.HARDDIFFICULTY then
		self.BaseWaveFunds = 1800
	elseif self.Difficulty <= GameActivity.NUTSDIFFICULTY then
		self.BaseWaveFunds = 2250
	elseif self.Difficulty <= GameActivity.MAXDIFFICULTY then
		self.BaseWaveFunds = 2625
	end

	War:DebugOnlyPrint("Base Wave Funds: " .. self.BaseWaveFunds)
	War:DebugOnlyPrint("Base Spawn Time: " .. self.BaseSpawnTime)
	War:DebugOnlyPrint("Spawn Time Variation: " .. self.RandomSpawnVariation)
end

-- Deterministic fallback tech when a team has no valid tech assigned (e.g. CLI launches without
-- preset Team Techs). Prefers the standard faction order, then any installed faction sorted by name.
function War:GetFallbackTeamTech(team)
	local preferredTechs = {"Coalition.rte", "Ronin.rte", "Imperatus.rte", "Dummy.rte"}
	if self.AllFactions == nil then
		return nil
	end
	if team ~= nil and team >= 0 then
		local preferred = preferredTechs[team + 1]
		if preferred ~= nil and self.AllFactions[preferred] ~= nil then
			return preferred
		end
	end
	if self.SortedFactionTechs == nil then
		self.SortedFactionTechs = {}
		for fileName, _ in pairs(self.AllFactions) do
			if fileName ~= "-All-" then
				table.insert(self.SortedFactionTechs, fileName)
			end
		end
		table.sort(self.SortedFactionTechs)
	end
	local factionCount = #self.SortedFactionTechs
	if factionCount > 0 then
		local index = 1
		if team ~= nil and team >= 0 then
			index = (team % factionCount) + 1
		end
		return self.SortedFactionTechs[index]
	end
	return "-All-"
end

function War:GetTeamTechName(team)
	local tech = self:GetTeamTech(team)
	if tech == nil or tech == "" or tech == "-Random-" then
		tech = (self.TeamTechs ~= nil) and self.TeamTechs[team] or nil
	end
	if tech ~= nil and tech ~= "-All-" and (self.AllFactions == nil or self.AllFactions[tech] == nil) then
		tech = nil
	end
	if tech == nil or tech == "" then
		tech = War:GetFallbackTeamTech(team)
	end
	return tech
end

function War:SetupFactionTechs()
	-- Collect list of all faction techs
	self.TeamFactions = {}
	self.UnusedFactions = {}
	self.AllFactions = {}
	self.AllBombs = {}
	self.TeamTechs = {}
	self.SortedFactionTechs = nil
	for module in PresetMan.Modules do
		if module.IsFaction then
			local faction = {}
			faction.Name = module.FriendlyName
			faction.FileName = module.FileName
			-- Attributes for determining what craft/weapons to include
			faction.HasDropship = false
			faction.HasRocket = false
			faction.HasCrate = false
			faction.HasSniper = false
			faction.HasExplosive = false
			faction.HasCQB = false

			for entity in module.Presets do
				-- Check what, if any, crafts the faction has
				if IsACDropShip(entity) and ToACDropShip(entity).Buyable and ToACDropShip(entity).RandomWeight > 0 then
					faction.HasDropship = true
				elseif IsACRocket(entity) and not ToACRocket(entity):HasObjectInGroup("Craft - Crates") and ToACRocket(entity).Buyable and ToACRocket(entity).RandomWeight > 0 then
					faction.HasRocket = true
				elseif IsACRocket(entity) and ToACRocket(entity):HasObjectInGroup("Craft - Crates") and ToACRocket(entity).Buyable and ToACRocket(entity).RandomWeight > 0 then
					faction.HasCrate = true
				end
				-- Check what types of weapons the faction has
				if IsHDFirearm(entity) and ToHDFirearm(entity):HasObjectInGroup("Weapons - Sniper") then
					faction.HasSniper = true
				elseif IsHDFirearm(entity) and ToHDFirearm(entity):HasObjectInGroup("Weapons - Explosive") then
					faction.HasExplosive = true
				elseif IsHDFirearm(entity) and ToHDFirearm(entity):HasObjectInGroup("Weapons - CQB") then
					faction.HasCQB = true
				end
			end

			-- If no craft, we will use base craft
			if not faction.HasDropship and not faction.HasRocket and not faction.HasCrate then
				faction.HasDropship = true
				faction.HasRocket = true
				faction.HasCrate = true
			end

			-- Some vanilla techs (all but Dummy) will always use all craft
			if string.find("Coalition,Imperatus,Techion,Ronin,Browncoats", faction.Name) ~= nil then
				faction.HasDropship = true
				faction.HasRocket = true
				faction.HasCrate = true
			end

			-- Get list of techs used and not used by teams
			local alreadyExists = false
			for _, team in pairs(self.GameState.ActiveTeams) do
				if faction.FileName == self:GetTeamTech(team) then
					self.TeamFactions[team] = faction
					alreadyExists = true
				end
			end
			if not alreadyExists then
				table.insert(self.UnusedFactions, faction)
			end
			-- Let's also make a complete list for other things
			self.AllFactions[faction.FileName] = faction
		end

		for entity in module.Presets do
			if IsTDExplosive(entity) and ToTDExplosive(entity):HasObjectInGroup("Bombs - Payloads") and ToTDExplosive(entity).Buyable and ToTDExplosive(entity):GetGoldValue(0, 1, 1) <= (self.BaseWaveFunds / 3) then
				local bomb = {}
				bomb.Faction = module.FileName
				bomb.PresetName = entity.PresetName
				table.insert(self.AllBombs, bomb)
			end
		end
	end

	if self.Debug then
		print("--BOMBS--")
		for _, bomb in pairs(self.AllBombs) do
			print(bomb.Faction .. " - " .. bomb.PresetName)
		end
		print("---------")
	end

	self.AllFactions["-All-"] = {
		Name = "All",
		FileName = "Base.rte",
		HasDropship = true,
		HasRocket = true,
		HasCrate = true,
		HasSniper = true,
		HasExplosive = true,
		HasCQB = true
	}

	-- Resolve a valid tech for every active team. Presets normally set Team1Tech..Team4Tech, but
	-- if a team launches without one (e.g. CLI) or names a missing tech, choose a deterministic
	-- installed faction so later self.AllFactions[tech] lookups are never nil.
	local usedTechs = {}
	for _, team in pairs(self.GameState.ActiveTeams) do
		local tech = self:GetTeamTech(team)
		if tech ~= "-All-" and (tech == nil or tech == "" or tech == "-Random-" or self.AllFactions[tech] == nil) then
			tech = War:GetFallbackTeamTech(team)
		end
		self.TeamTechs[team] = tech
		if self.TeamFactions[team] == nil then
			if tech ~= "-All-" and tech ~= nil and self.AllFactions[tech] ~= nil then
				self.TeamFactions[team] = self.AllFactions[tech]
			else
				self.TeamFactions[team] = self.AllFactions["-All-"]
			end
		end
		if tech ~= nil and tech ~= "-All-" then
			usedTechs[tech] = true
		end
	end

	-- Keep the unused pool consistent with fallback assignments (used by mercenary / "-All-" waves)
	for i = #self.UnusedFactions, 1, -1 do
		if usedTechs[self.UnusedFactions[i].FileName] then
			table.remove(self.UnusedFactions, i)
		end
	end
end

function War:SetupScene()
	-- Remove any doors
	for actor in MovableMan.AddedActors do
		if IsADoor(actor) then
			-- Give every door to the defender team
			actor.ToDelete = true
		end
	end
end

function War:SetupMap()
	-- Create a grid of locations 50x50 pixels apart (or closest to that divisible by scene size)

	-- We want to avoid having more than 15000 locations, so adjust grid size if needed
	-- No more than 50
	local estimatedLocations = math.floor((SceneMan.SceneWidth / self.MapBaseGridSize) * (SceneMan.SceneHeight / self.MapBaseGridSize))
	while estimatedLocations > 15000 and self.MapBaseGridSize < 50 do
		self.MapBaseGridSize = self.MapBaseGridSize + 1
		estimatedLocations = math.floor((SceneMan.SceneWidth / self.MapBaseGridSize) * (SceneMan.SceneHeight / self.MapBaseGridSize))
	end

	local mapGridSizeX = self.MapBaseGridSize
	local mapGridWidth = math.floor(SceneMan.SceneWidth / mapGridSizeX)
	local mapGridSizeY = self.MapBaseGridSize
	local mapGridHeight = math.floor(SceneMan.SceneHeight / mapGridSizeY)

	-- With n remainder, we need to add 1 pixel to every m squares to align to the full width
	local remainderX = SceneMan.SceneWidth % mapGridSizeX
	local addPixelEveryX = math.floor(mapGridWidth / remainderX)
	local remainderY = SceneMan.SceneHeight % mapGridSizeY
	local addPixelEveryY = math.floor(mapGridHeight / remainderY)

	-- Change updates per frame to take 500 frames to update whole map (min 10, max 30)
	self.MapUpdatesPerFrame = math.min(30, math.max(20, math.floor((mapGridWidth * mapGridHeight) / 500)))

	for x = 0, mapGridWidth - 1 do
		for y = 0, mapGridHeight - 1 do
			local pos = Vector(math.floor((x + 0.5) * mapGridSizeX), math.floor((y + 0.5) * mapGridSizeY))

			-- 50% offset every other row for better coverage (hex pattern)
			if y % 2 == 1 then
				pos.X = pos.X + mapGridSizeX / 2
				if pos.X > SceneMan.SceneWidth then
					pos.X = SceneMan.SceneWidth
				end
			end

			-- Add extra pixels to spread out remainder
			if remainderX > 0 and addPixelEveryX > 0 and x % addPixelEveryX == 0 then
				pos.X = pos.X + 1
			end

			if remainderY > 0 and addPixelEveryY > 0 and y % addPixelEveryY == 0 then
				pos.Y = pos.Y + 1
			end

			local isValidObjective = War:IsValidObjectiveZone(pos)
			local location = {
				Pos = pos,
				IsValidObjective = isValidObjective,
				IsValidLanding = War:IsValidLandingZone(pos, isValidObjective)
			}
			table.insert(self.Map, location)
		end
	end

	War:DebugOnlyPrint("Total grid size: " .. #self.Map .. " locations")
	War:DebugOnlyPrint(mapGridWidth .. " x " .. mapGridHeight .. " (" .. mapGridSizeX .. "x" .. mapGridSizeY .. " pixels each)")
	War:DebugOnlyPrint("Updating " .. self.MapUpdatesPerFrame .. " locations per frame")
end

function War:SetupCraftDeploymentAreas()
	-- Find all valid craft deployment areas on the map
	local numAreas = SceneMan.SceneWidth / self.CraftDeploymentAreaSpacing
	for i = 0, numAreas - 1 do
		local posX = i * self.CraftDeploymentAreaSpacing
		local isValid = War:CanPlaceReinforceCraft(Vector(posX, 0), self.CraftDeploymentAreaSpacing)
		table.insert(self.CraftDeploymentAreas,
			{
				PosX = posX,
				IsValid = isValid
			}
		)
	end
end



------------------------------
------------------------------
-- Activity state handlers
------------------------------
------------------------------

function War:ScreenTextHandler()
	-- tracy.ZoneBegin("ScreenTextHandler")
	local localEvents = self.GameState.Events
	local localDrawTextPrimitive = PrimitiveMan.DrawTextPrimitive

	-- Handle game start message
	for _, screenPlayer in pairs(self.GameState.ActivePlayers) do
		if not self.GameState.StartTimer:IsPastSimMS(self.GameState.StartTime) then
			local screenPos = CameraMan:GetOffset(screenPlayer)
			local textPos = Vector(FrameMan.PlayerScreenWidth / 2, FrameMan.PlayerScreenHeight / 6)
			local text = "Game starting..."
			text = text .. "\nSettings can be changed in the Objective Zone's pie menu."
			if self.Debug then
				text = text .. "\nDEBUG MODE IS ENABLED"
			end
			localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, text, false, 1)
		end
	end


	-- Handle events
	for _, screenPlayer in pairs(self.GameState.ActivePlayers) do
		local eventHeight = 50
		local screenPos = CameraMan:GetOffset(screenPlayer)
		local textPos
		if localEvents.OngoingEventType == "Bombs" then
			if not localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
				textPos = Vector(FrameMan.PlayerScreenWidth / 2, eventHeight)
				localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Incoming Orbital Strike!", false, 1)
			end
		elseif localEvents.OngoingEventType == "Debris" then
			if not localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
				textPos = Vector(FrameMan.PlayerScreenWidth / 2, eventHeight)
				localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Incoming Debris Field! Impact in " .. math.max(math.floor((localEvents.OngoingEventCountdownTime - localEvents.OngoingEventCountdown.ElapsedSimTimeMS) / 1000), 0) .. "s...", false, 1)
			elseif localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
				textPos = Vector(FrameMan.PlayerScreenWidth / 2, eventHeight)
				localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "WARNING: Falling Debris! Estimated " .. math.max(math.floor((localEvents.OngoingEventTime - localEvents.OngoingEventTimer.ElapsedSimTimeMS) / 1000), 0) .. "s remaining...", false, 1)
			end
		elseif localEvents.OngoingEventType == "Invasion" then
			if not localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
				textPos = Vector(FrameMan.PlayerScreenWidth / 2, eventHeight)
				localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Unaligned mercenary wave arriving in " .. math.max(math.floor((localEvents.OngoingEventCountdownTime - localEvents.OngoingEventCountdown.ElapsedSimTimeMS) / 1000), 0) .. "s...", false, 1)
			end
		elseif localEvents.OngoingEventType == "FasterDrops" then
			if localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
				textPos = Vector(FrameMan.PlayerScreenWidth / 2, eventHeight)
				localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Trade Star orbiting directly overhead! Reinforcement wave travel time reduced for " .. math.max(math.floor((localEvents.OngoingEventTime - localEvents.OngoingEventTimer.ElapsedSimTimeMS) / 1000), 0) .. "s...", false, 1)
			end
		elseif localEvents.OngoingEventType == "BoostBudget" then
			if localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
				textPos = Vector(FrameMan.PlayerScreenWidth / 2, eventHeight)
				localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Intensified operations! Reinforcement wave sizes increased for " .. math.max(math.floor((localEvents.OngoingEventTime - localEvents.OngoingEventTimer.ElapsedSimTimeMS) / 1000), 0) .. "s...", false, 1)
			end
		end
	end

	for _, screenPlayer in pairs(self.GameState.ActivePlayers) do
		if not self.Controls.HideHUD.Value[screenPlayer] then
			-- Get the screen position of the player
			local screenPos = CameraMan:GetOffset(screenPlayer)

			-- tracy.ZoneBegin("ScreenTextHandler - Points")
			-- Draw the team points
			local text = ""
			for _, team in pairs(self.GameState.ActiveTeams) do
				local multiplierText  = ""
				if self.Debug then
					multiplierText = " (x" .. string.format("%.2f", War:GetTeamCatchupMultiplier(team)) .. ")"
				end
				text = text .. "Team " .. team + 1 .. " (" ..self.TeamFactions[team].Name .. "): " .. self.GameState.TeamPoints[team] .. " points" .. multiplierText .. "\n"
			end
			local textPos = Vector(FrameMan.PlayerScreenWidth - 15, 5)
			localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Scoreboard", false, 2)
			textPos = textPos + Vector(0, 15)
			localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, text, true, 2)
			-- tracy.ZoneEnd("ScreenTextHandler - Points")

			-- tracy.ZoneBegin("ScreenTextHandler - Relative Power")
			-- Draw the team gold
			textPos = Vector(3, 15)
			text = ""
			local teamRelativePower = self.GameState.CachedRelativePower
			local numLines = 0
			if #teamRelativePower == #self.GameState.ActiveTeams then
				for _, team in pairs(self.GameState.ActiveTeams) do
					local goldValueText  = ""
					if self.Debug then
						local teamGoldValues = self.GameState.CachedTeamGoldValues
						goldValueText = " (" .. string.format("%i", teamGoldValues[team]) .. "oz)"
					end
					text = text .. "Team " .. team + 1 .. " (" ..self.TeamFactions[team].Name .. "): " .. string.format("%i", teamRelativePower[team] * 100) .. "%" .. goldValueText .. "\n"
					numLines = numLines + 1
				end
			end
			localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, "Relative Army Strength", false, 0)
			textPos = textPos + Vector(0, 15)
			localDrawTextPrimitive(PrimitiveMan, screenPlayer, screenPos + textPos, text, true, 0)
			-- tracy.ZoneEnd("ScreenTextHandler - Relative Power")
		end
	end
	-- tracy.ZoneEnd("ScreenTextHandler")
end

function War:ObjectiveMarkerHandler()
	-- tracy.ZoneBegin("ObjectiveMarkerHandler")
	local localCaptureZone = self.GameState.CaptureZone
	local localEvents = self.GameState.Events

	self:ClearObjectivePoints() -- Clear the points, as they are re-added each frame.

	-- Add a marker for the next wave
	if #self.GameState.UpcomingWaves > 0 and self.GameState.UpcomingWaves[1].DropZoneSelected then
		for _, team in pairs(self.GameState.ActiveTeams) do
			local tag = "Team " .. self.GameState.UpcomingWaves[1].Team + 1 .. " Reinforcements"
			if self.GameState.UpcomingWaves[1].WaveType ~= "Normal" then
				-- For Mercenary, show the faction name
				if self.GameState.UpcomingWaves[1].WaveType == "Mercenary" then
					tag = tag .. "\nMercenaries - " .. self.GameState.UpcomingWaves[1].MercenaryName
				else
					tag = tag .. "\n" .. self.GameState.UpcomingWaves[1].WaveType .. " Specialists"
				end
			end
			tag = tag .. "\n" .. math.max(math.floor((self.GameState.UpcomingWaves[1].TimeToDrop - self.GameState.UpcomingWaves[1].WaveTimer.ElapsedSimTimeMS) / 1000), 0) .. "s"
			self:AddObjectivePoint(
				tag,
				self.GameState.UpcomingWaves[1].MarkerPos + Vector(0, -50),
				team,
				GameActivity.ARROWDOWN
			)
		end
	end

	-- Add markers for the capture zone
	if localCaptureZone ~= nil then
		for _, team in pairs(self.GameState.ActiveTeams) do
			local message = "Objective Capture Zone"

			if localCaptureZone.DecayTimer:IsPastSimMS(localCaptureZone.DecayTime - 30000) then
				message = message .. "\nDecays in " .. math.floor((localCaptureZone.DecayTime - localCaptureZone.DecayTimer.ElapsedSimTimeMS) / 1000) .. "s"
			elseif localCaptureZone.State == "Contested" then
				if localCaptureZone.NumTeamsPresent == 0 then
					message = message .. "\nUncontested"
				elseif localCaptureZone.NumTeamsPresent == 1 then
					message = message .. "\nTeam " .. next(localCaptureZone.TeamsPresent) + 1 .. " securing objective (" .. string.format("%i", (localCaptureZone.CurrentProgress / localCaptureZone.TimeToControl) * 100) .. "%)"
				else
					message = message .. "\nTeams "
					for team, _ in pairs(localCaptureZone.TeamsPresent) do
						message = message .. team + 1 .. ", "
					end
					message = message:sub(1, -3) -- Remove trailing comma and space
					message = message .. " contesting for control!"
				end
			elseif localCaptureZone.State == "Controlled" then
				message = message .. "\nControlled by Team " .. localCaptureZone.OwningTeam + 1
				if localCaptureZone.NumTeamsPresent == 0 then
					message = message .. "\nNo forces present!"
				elseif localCaptureZone.NumTeamsPresent == 1 then
					message = message .. "\nCapturing... (" .. string.format("%i", (localCaptureZone.CurrentProgress / localCaptureZone.TimeToCapture) * 100) .. "%)"
				else
					message = message .. "\nContested!"
				end
			elseif localCaptureZone.State == "Captured" then
				message = message .. "\nTeam " .. localCaptureZone.OwningTeam + 1 .. " captured the point!"
				message = message .. "\nNext objective in " .. math.floor((localCaptureZone.LingerTime - localCaptureZone.LingerTimer.ElapsedSimTimeMS) / 1000) .. "s"
			end

			self:AddObjectivePoint(
				message,
				Vector(localCaptureZone.Pos.X, localCaptureZone.Pos.Y),
				team,
				GameActivity.ARROWDOWN
			)
		end
	end

	-- Add marker for events
	if localEvents.OngoingEventType == "Bombs" then
		if localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
			for _, team in pairs(self.GameState.ActiveTeams) do
				self:AddObjectivePoint(
					"Ongoing Orbital Strike!",
					Vector(localEvents.EventPos.X, localEvents.EventPos.Y - 50),
					team,
					GameActivity.ARROWDOWN
				)
			end
		else
			for _, team in pairs(self.GameState.ActiveTeams) do
				self:AddObjectivePoint(
					"Incoming Orbital Strike in " .. math.floor((localEvents.OngoingEventCountdownTime - localEvents.OngoingEventCountdown.ElapsedSimTimeMS) / 1000) .. "s!",
					Vector(localEvents.EventPos.X, localEvents.EventPos.Y - 50),
					team,
					GameActivity.ARROWDOWN
				)
			end
		end
	elseif localEvents.OngoingEventType == "Invasion" then
		for _, team in pairs(self.GameState.ActiveTeams) do
			local tag = "Unaligned mercenaries"
			tag = tag .. "\n" .. math.max(math.floor((localEvents.OngoingEventCountdownTime - localEvents.OngoingEventCountdown.ElapsedSimTimeMS) / 1000), 0) .. "s"
			self:AddObjectivePoint(
				tag,
				Vector(localEvents.InvasionWave.MarkerPos.X, localEvents.InvasionWave.MarkerPos.Y - 50),
				team,
				GameActivity.ARROWDOWN
			)
		end
	end
	-- tracy.ZoneEnd("ObjectiveMarkerHandler")
end

function War:WaveHandler()
	-- tracy.ZoneBegin("WaveHandler")
	-- Try to prepare two waves in advance
	if #self.GameState.UpcomingWaves < 2 then
		local teamGoldValues = War:AllTeamsGoldValue()
		if teamGoldValues[self.GameState.ActiveTeams[self.GameState.NextTeamReinforcingIndex]] < self.MaxUnitValuePerTeam then
			War:PrepareUpcomingWave(self.GameState.ActiveTeams[self.GameState.NextTeamReinforcingIndex], false)
		end
		-- Set next team
		if self.GameState.NextTeamReinforcingIndex == self.GameState.NumTeams - 1 then
			self.GameState.NextTeamReinforcingIndex = 0
		else
			self.GameState.NextTeamReinforcingIndex = self.GameState.NextTeamReinforcingIndex + 1
		end
	end

	-- Get the next upcoming wave
	local wave = self.GameState.UpcomingWaves[1]

	if wave ~= nil and not wave.DropZoneSelected then
		-- Setup drop zone
		War:GetDropZoneLocation(wave)
	end

	-- If the wave is ready to drop, drop it
	if wave ~= nil and (wave.WaveTimer:IsPastSimMS(wave.TimeToDrop) or (self.Debug and self.Controls.DebugSpawnWave.Value)) and MovableMan:GetMOIDCount() < self.MOIDLimit then
		War:DeployNextWave(wave)

		-- Pop the wave from the queue
		self.GameState.PreviousWavePos = wave.MarkerPos
		local timeRemaining = wave.TimeToDrop - wave.WaveTimer.ElapsedSimTimeMS
		table.remove(self.GameState.UpcomingWaves, 1)

		if self.Debug and self.Controls.DebugSpawnWave.Value then
			self.Controls.DebugSpawnWave.Value = false

			-- Advance the next wave time up
			for _, nextWave in pairs(self.GameState.UpcomingWaves) do
				nextWave.TimeToDrop = nextWave.TimeToDrop - timeRemaining
			end
		end
	end
	-- tracy.ZoneEnd("WaveHandler")
end

function War:BrainHandler()
	-- tracy.ZoneBegin("BrainHandler")
	-- Move all observer brains to the capture zone
	if self.GameState.CaptureZone ~= nil then
		for _, brain in pairs(self.GameState.ObserverBrains) do
			if brain ~= nil then
				brain.Pos = self.GameState.CaptureZone.Pos
			end
		end
	end
	-- tracy.ZoneEnd("BrainHandler")
end

function War:CaptureZoneHandler()
	-- tracy.ZoneBegin("CaptureZoneHandler")
	local localCaptureZone = self.GameState.CaptureZone

	if localCaptureZone == nil or localCaptureZone.State == "Completed" or localCaptureZone.DecayTimer:IsPastSimMS(localCaptureZone.DecayTime) then
		localCaptureZone = War:SetupNewCaptureZone()
		-- Set all actors to brainhunt
		for actor in MovableMan.Actors do
			if not actor:HasObjectInGroup("Brains") and not actor:HasObjectInGroup("Craft") then
				actor.AIMode = Actor.AIMODE_BRAINHUNT
			end
		end
	else
		-- Clear teams present
		localCaptureZone.TeamsPresent = {}
		localCaptureZone.NumTeamsPresent = 0
		-- Check if there are actors in the capture zone
		for actor in MovableMan.Actors do
			local distanceFromZone = SceneMan:ShortestDistance(actor.Pos, localCaptureZone.Pos, SceneMan.SceneWrapsX).Magnitude
			if (not actor:HasObjectInGroup("Brains")) and distanceFromZone < self.CaptureZoneDiameter / 2 and actor:HasObjectInGroup("Actors") and actor.Team > -1 then
				if localCaptureZone.TeamsPresent[actor.Team] == nil then
					localCaptureZone.NumTeamsPresent = localCaptureZone.NumTeamsPresent + 1
					localCaptureZone.TeamsPresent[actor.Team] = true
				end

				-- Set actors right on top of the point to patrol or sentry
				if distanceFromZone < 25 and actor.AIMode == Actor.AIMODE_BRAINHUNT then
					if math.random() < 0.2 then
						actor.AIMode = Actor.AIMODE_SENTRY
					else
						actor.AIMode = Actor.AIMODE_PATROL
					end
				end
			else
				-- Set actors outside the zone to brainhunt
				if actor.AIMode == Actor.AIMODE_PATROL then
					actor.AIMode = Actor.AIMODE_BRAINHUNT
				end
			end
		end

		-- State management for zone
		if localCaptureZone.State == "Contested" then
			-- If only one team is contesting, start or continue controlling
			if localCaptureZone.NumTeamsPresent == 1 then
				local team = next(localCaptureZone.TeamsPresent)
				if localCaptureZone.OwningTeam ~= team then
					localCaptureZone.OwningTeam = team
					localCaptureZone.CurrentProgress = 0
				else
					localCaptureZone.CurrentProgress = localCaptureZone.CurrentProgress + TimerMan.DeltaTimeSecs
				end

				-- If the progress is complete, set to controlled
				if localCaptureZone.CurrentProgress >= localCaptureZone.TimeToControl then
					localCaptureZone.State = "Controlled"

					-- Use any saved capture progress to resume capturing
					localCaptureZone.CurrentProgress = localCaptureZone.SavedTeamCaptureProgress[team]
				end
			else
				-- Reset progress if no or multiple teams are present
				localCaptureZone.CurrentProgress = 0
			end
		elseif localCaptureZone.State == "Controlled" then
			if localCaptureZone.NumTeamsPresent == 1 then
				local team = next(localCaptureZone.TeamsPresent)
				if localCaptureZone.OwningTeam ~= team then
					-- If a different team is the only one present, set to contested and that team as owner
					localCaptureZone.State = "Contested"
					localCaptureZone.OwningTeam = team
					localCaptureZone.CurrentProgress = 0
				else
					-- If the owning team is still present, continue capturing
					localCaptureZone.CurrentProgress = localCaptureZone.CurrentProgress + TimerMan.DeltaTimeSecs
					-- Save up to 75% of a team's capturing progress
					localCaptureZone.SavedTeamCaptureProgress[team] = math.min(localCaptureZone.CurrentProgress, localCaptureZone.TimeToCapture * 0.75)

					localCaptureZone.DecayTimer:Reset()
				end

				-- If the progress is complete, set to captured
				if localCaptureZone.CurrentProgress >= localCaptureZone.TimeToCapture then
					localCaptureZone.State = "Captured"
					localCaptureZone.CurrentProgress = 0
					localCaptureZone.LingerTimer:Reset()
					-- Give the team a point
					self.GameState.TeamPoints[team] = self.GameState.TeamPoints[team] + 1
				end
			end
		elseif localCaptureZone.State == "Captured" then
			-- If linger timer is past, set state to Completed
			if localCaptureZone.LingerTimer:IsPastSimMS(localCaptureZone.LingerTime) then
				localCaptureZone.State = "Completed"
			end
		end
	end

	self.GameState.CaptureZone = localCaptureZone
	-- tracy.ZoneEnd("CaptureZoneHandler")
end

function War:GameEventHandler()
	-- tracy.ZoneBegin("GameEventHandler")
	local localEvents = self.GameState.Events
	-- Handle in-game events, ie orbital bombing

	-- Debug instant start next event
	if self.Debug and self.Controls.DebugStartNextEvent.Value then
		self.Controls.DebugStartNextEvent.Value = false
		if localEvents.OngoingEventType == "" then
			localEvents.NextEventTimer:Reset()
			localEvents.NextEventTime = 0
		end
	end

	-- Handle starting an event
	if localEvents.NextEventTimer:IsPastSimMS(localEvents.NextEventTime) then
		localEvents.OngoingEventType = War:GetRandomEventType()

		if localEvents.OngoingEventType == "Bombs" then
			localEvents.OngoingEventTimer:Reset()
			localEvents.OngoingEventTime = localEvents.BaseEventTime / 5 -- 48s on normal config
			localEvents.OngoingEventCountdown:Reset()
			localEvents.OngoingEventCountdownTime = localEvents.BaseEventTime / 15 -- 16s on normal config
			localEvents.EventPos = Vector(0, 0)

			local posX = War:GetRandomScenePosX(math.min(localEvents.BombWidth, SceneMan.SceneWidth / 4))

			SceneMan:CastTerrainPenetrationRay(Vector(posX, 10), Vector(0, SceneMan.SceneHeight), localEvents.EventPos, 1, 0)

			-- Generate Bomb Queue
			localEvents.BombQueue = {}
			local bombBudget = self.BaseWaveFunds * 2
			while bombBudget > 0 do
				local selectedBomb = self.AllBombs[math.random(#self.AllBombs)]
				local bomb = CreateTDExplosive(selectedBomb.PresetName, selectedBomb.Faction)
				bombBudget = bombBudget - bomb:GetTotalValue(0, 1, 1)
				table.insert(localEvents.BombQueue, bomb)
			end
			localEvents.BombTime = (localEvents.OngoingEventTime - localEvents.OngoingEventCountdownTime - 250) / #localEvents.BombQueue
		elseif localEvents.OngoingEventType == "Debris" then
			localEvents.OngoingEventTimer:Reset()
			localEvents.OngoingEventTime = localEvents.BaseEventTime / 6 -- 40s on normal config
			localEvents.OngoingEventCountdown:Reset()
			localEvents.OngoingEventCountdownTime = localEvents.BaseEventTime / 24 -- 10s on normal config
			localEvents.EventPos = Vector(0, 0)
		elseif localEvents.OngoingEventType == "Invasion" then
			localEvents.OngoingEventTimer:Reset()
			localEvents.OngoingEventTime = localEvents.BaseEventTime / 12 -- 20s on normal config
			localEvents.OngoingEventCountdown:Reset()
			localEvents.OngoingEventCountdownTime = localEvents.BaseEventTime / 15 -- 16s on normal config

			localEvents.InvasionWave = War:GenerateWaveSettings(-1, false)
			War:GetDropZoneLocation(localEvents.InvasionWave)
		elseif localEvents.OngoingEventType == "FasterDrops" then
			localEvents.OngoingEventTimer:Reset()
			localEvents.OngoingEventTime = localEvents.BaseEventTime / 3 -- 80s on normal config
			localEvents.OngoingEventCountdown:Reset()
			localEvents.OngoingEventCountdownTime = 0

			-- Update all upcoming waves to have faster drop times
			for _, wave in pairs(self.GameState.UpcomingWaves) do
				wave.TimeToDrop = (wave.TimeToDrop - wave.WaveTimer.ElapsedSimTimeMS) * 0.6 + wave.WaveTimer.ElapsedSimTimeMS
			end
		elseif localEvents.OngoingEventType == "BoostBudget" then
			localEvents.OngoingEventTimer:Reset()
			localEvents.OngoingEventTime = localEvents.BaseEventTime / 3 -- 80s on normal config
			localEvents.OngoingEventCountdown:Reset()
			localEvents.OngoingEventCountdownTime = 0
		end

		localEvents.NextEventTime = localEvents.BaseEventTime + (math.random(localEvents.EventTimeVariation) - localEvents.EventTimeVariation / 2)
		localEvents.NextEventTimer:Reset()
	end

	-- Handle ongoing event
	if localEvents.OngoingEventType ~= "" and not localEvents.OngoingEventTimer:IsPastSimMS(localEvents.OngoingEventTime) then
		if localEvents.OngoingEventCountdown:IsPastSimMS(localEvents.OngoingEventCountdownTime) then
			if localEvents.OngoingEventType == "Bombs" then
				if localEvents.BombTimer:IsPastSimMS(localEvents.BombTime) and #localEvents.BombQueue > 0 then
					local bomb = localEvents.BombQueue[1]
					bomb.Pos = Vector(localEvents.EventPos.X + (math.random(localEvents.BombWidth) - (localEvents.BombWidth / 2)), -200)
					bomb.Team = -1

					MovableMan:AddMO(bomb)

					table.remove(localEvents.BombQueue, 1)

					localEvents.BombTimer:Reset()
				end
			elseif localEvents.OngoingEventType == "Debris" then
				if localEvents.BombTimer:IsPastSimMS(3000) then
					local debrisCraft
					if math.random() < 0.5 then
						debrisCraft = RandomACRocket("Craft", "Base.rte")
					else
						debrisCraft = RandomACDropShip("Craft", "Base.rte")
					end

					-- Set debris Pos and Vel
					debrisCraft.Pos = Vector(War:GetRandomScenePosX(400), -200)
					if SceneMan.SceneWrapsX and debrisCraft.Pos.X < SceneMan.SceneWidth / 4 then
						debrisCraft.Vel = Vector(RangeRand(0, 50), 0)
					elseif SceneMan.SceneWrapsX and debrisCraft.Pos.X > (SceneMan.SceneWidth / 4) * 3 then
						debrisCraft.Vel = Vector(RangeRand(-50, 0), 0)
					else
						debrisCraft.Vel = Vector(RangeRand(-50, 50), 0)
					end

					debrisCraft.Team = -1
					-- debrisCraft.AIMode = Actor.AIMODE_SCUTTLE
					MovableMan:AddMO(debrisCraft)

					debrisCraft:GibThis()

					localEvents.BombTimer:Reset()
				end
			elseif localEvents.OngoingEventType == "Invasion" then
				-- Not ongoing over time, deploy and end
				War:DeployReinforcements(localEvents.InvasionWave, self.BaseWaveFunds * 3)

				localEvents.OngoingEventType = ""
			elseif localEvents.OngoingEventType == "FasterDrops" then
				-- Handled in wave generation
			elseif localEvents.OngoingEventType == "BoostBudget" then
				-- Handled in wave deployment
			end
		end
	elseif localEvents.OngoingEventType ~= "" then
		localEvents.OngoingEventType = ""
	end

	self.GameState.Events = localEvents
	-- tracy.ZoneEnd("GameEventHandler")
end

function War:GetRandomEventType()
	local waveWeights = {}
	waveWeights["Bombs"] = tonumber(self.Config.EventWeightBombs)
	waveWeights["Debris"] = tonumber(self.Config.EventWeightDebris)
	waveWeights["Invasion"] = tonumber(self.Config.EventWeightInvasion)
	waveWeights["FasterDrops"] = tonumber(self.Config.EventWeightFasterDrops)
	waveWeights["BoostBudget"] = tonumber(self.Config.EventWeightBoostBudget)

	return War:RandomWeightedSelection(waveWeights, "Bombs")
end

function War:IntervalUpdateHandler()
	-- Some things we don't want to do every frame
	if self.IntervalUpdateTimer:IsPastSimMS(self.IntervalUpdateTime) then
		self.GameState.CachedRelativePower = War:AllTeamsRelativePower()
		self.GameState.CachedTeamGoldValues = War:AllTeamsGoldValue()

		self.IntervalUpdateTimer:Reset()
	end
end

function War:MapHandler()
	-- Update some map zones each frame
	War:UpdateMapZones()

	War:UpdateCraftDeploymentAreas()
end

function War:DebugViewHandler()
	local success = 253
	local fail = 13

	if self.Debug and self.Controls.DebugShowMap.Value then
		for _, screenPlayer in pairs(self.GameState.ActivePlayers) do
			-- Draw all valid map locations
			for _, location in pairs(self.Map) do
				-- PrimitiveMan:DrawCirclePrimitive(screenPlayer, location.Pos, 3, 166)
				if location.IsValidObjective then
					PrimitiveMan:DrawCirclePrimitive(screenPlayer, location.Pos, 5, success)
				else
					-- PrimitiveMan:DrawCirclePrimitive(screenPlayer, location.Pos, 5, fail)
				end

				if location.IsValidLanding then
					PrimitiveMan:DrawCircleFillPrimitive(screenPlayer, location.Pos, 3, success)
				else
					-- PrimitiveMan:DrawCircleFillPrimitive(screenPlayer, location.Pos, 3, fail)
				end
			end

			-- Draw the capture zone
			if self.GameState.CaptureZone ~= nil then
				PrimitiveMan:DrawCirclePrimitive(screenPlayer, self.GameState.CaptureZone.Pos, self.CaptureZoneDiameter / 2, success)
			end
		end
	end

	if self.Debug then
		for _, screenPlayer in pairs(self.GameState.ActivePlayers) do
			for _, area in pairs(self.CraftDeploymentAreas) do
				if area.IsValid then
					PrimitiveMan:DrawBoxFillPrimitive(screenPlayer, Vector(area.PosX + 1, 0), Vector(area.PosX + self.CraftDeploymentAreaSpacing - 1, 10), success)
				else
					PrimitiveMan:DrawBoxFillPrimitive(screenPlayer, Vector(area.PosX + 1, 0), Vector(area.PosX + self.CraftDeploymentAreaSpacing - 1, 10), fail)
				end
			end
		end
	end
end



------------------------------
------------------------------
-- Map functions
------------------------------
------------------------------

function War:UpdateMapZones()
	-- Every tick, we will process the next X zones and check for valid objective and landing zones
	local currentIndex = self.MapUpdateIndex

	for i = 1, self.MapUpdatesPerFrame do
		if currentIndex > #self.Map then
			currentIndex = 1
		end

		local location = self.Map[currentIndex]
		local isValidObjective = War:IsValidObjectiveZone(location.Pos)
		location.IsValidObjective = isValidObjective
		location.IsValidLanding = War:IsValidLandingZone(location.Pos, isValidObjective)

		self.Map[currentIndex] = location

		currentIndex = currentIndex + 1
	end

	self.MapUpdateIndex = currentIndex
end

function War:IsValidObjectiveZone(pos)
	-- Return true if the position is a valid objective zone

	-- Check distance from edge
	if not SceneMan.SceneWrapsX then
		local minDistanceToEdge = math.min(100, SceneMan.SceneWidth / 4)
		if pos.X < minDistanceToEdge or pos.X > SceneMan.SceneWidth - minDistanceToEdge then
			return false
		end
	end

	-- Must be at least 100px from top of map
	if pos.Y < 100 then
		return false
	end

	-- Check that there is solid ground below pos
	local groundCheck = Vector(0, 200)
	local groundPos = Vector(0, 0)
	local hitSomething = SceneMan:CastTerrainPenetrationRay(pos, groundCheck, groundPos, 1, 0)
	if not hitSomething or groundPos.Y - pos.Y > self.MapBaseGridSize * 2 - 1 then
		return false
	end

	-- Don't want it on a cliff - check MapBaseGridSize to left and right, cannot be >50px lower
	local cliffCheckDistance = self.MapBaseGridSize
	local directions = {
		Vector(-cliffCheckDistance, 0), -- Left
		Vector(cliffCheckDistance, 0),  -- Right
	}
	for _, direction in pairs(directions) do
		local start = Vector(pos.X + direction.X, pos.Y)
		local trace = Vector(0, 200)
		local endPos = Vector(0, 0)
		SceneMan:CastTerrainPenetrationRay(start, trace, endPos, 1, 0)
		if endPos.Y - pos.Y > self.MapBaseGridSize * 3 then
			return false
		end
	end

	-- Check that pos has enough open space around it
	-- Looking for at least 50px of open space, either left or right
	local directionsToCheck = {
		Vector(-200, 0), -- Left
		Vector(200, 0),  -- Right
	}
	local horizontalSpace = 0
	for _, direction in pairs(directionsToCheck) do
		local trace = direction
		local endPos = Vector(0, 0)
		SceneMan:CastTerrainPenetrationRay(pos, trace, endPos, 1, 0)
		local traveledX = math.abs(endPos.X - pos.X)
		horizontalSpace = horizontalSpace + traveledX
		if horizontalSpace >= 30 then
			break
		end
	end
	if horizontalSpace < 30 then
		return false
	end

	-- Check that pos has enough vertical space
	-- Looking for a total of 120px of open space, either above or below
	local verticalSpace = 0
	local directionsToCheck = {
		Vector(0, -200), -- Up
		Vector(0, 200),  -- Down
	}
	for _, direction in pairs(directionsToCheck) do
		local trace = direction
		local endPos = Vector(0, 0)
		SceneMan:CastTerrainPenetrationRay(pos, trace, endPos, 1, 0)
		local traveledY = math.abs(endPos.Y - pos.Y)
		verticalSpace = verticalSpace + traveledY
		if verticalSpace >= 40 then
			break
		end
	end
	if verticalSpace < 40 then
		return false
	end

	return true
end

function War:IsValidLandingZone(pos, isValidObjective)
	-- Return true if the position is a valid landing zone
	-- Same requirements as objective zone, plus:
	-- - needs a clear area with LOS to sky

	-- Run objective zone checks first
	if isValidObjective == nil then
		isValidObjective = War:IsValidObjectiveZone(pos)
	end
	if not isValidObjective then
		return false
	end

	-- Check that pos has clear sight of sky
	local traceToSky = Vector(0, -SceneMan.SceneHeight)
	local endPos = Vector(0, 0)
	local hitSomething = SceneMan:CastTerrainPenetrationRay(pos, traceToSky, endPos, 1, 0)
	if hitSomething then
		return false
	end

	-- Landing zone needs a clear width of sky LOS too
	-- Check that sky-to-ground rays left and right are clear
	-- Rays should end within self.MapBaseGridSize * 3 of same height or lower than pos
	local directionsToCheck = {
		Vector(-75, 0), -- Left
		Vector(75, 0),  -- Right
	}
	for _, direction in pairs(directionsToCheck) do
		local trace = Vector(0, SceneMan.SceneHeight)
		local start = Vector(pos.X + direction.X, 0)
		local endPos = Vector(0, 0)
		local hitSomething = SceneMan:CastTerrainPenetrationRay(start, trace, endPos, 1, 0)
		if hitSomething then
			if endPos.Y < pos.Y - self.MapBaseGridSize * 3 then
				return false
			end
		else
			-- If no ground was hit, fail
			return false
		end
	end

	return true
end



------------------------------
------------------------------
-- Craft deployment area functions
------------------------------
------------------------------

function War:UpdateCraftDeploymentAreas()
	local currentIndex = self.CraftDeploymentAreaUpdateIndex

	for i = 1, self.CraftDeploymentAreaUpdatesPerFrame do
		if currentIndex > #self.CraftDeploymentAreas then
			currentIndex = 1
		end

		local area = self.CraftDeploymentAreas[currentIndex]
		area.IsValid = War:CanPlaceReinforceCraft(Vector(area.PosX, 0), self.CraftDeploymentAreaSpacing)

		self.CraftDeploymentAreas[currentIndex] = area
		currentIndex = currentIndex + 1
	end

	self.CraftDeploymentAreaUpdateIndex = currentIndex
end

function War:CanPlaceReinforceCraft(pos, width)
	-- Check if there is sufficient vertical space in the area from pos.X to pos.X + width for a craft to land
	local minVertSpaceNeeded = 50
	local checkInterval = 10

	-- Must be >100px from sides of non-wrapping scenes
	if not SceneMan.SceneWrapsX then
		if pos.X < 100 or (pos.X + width) > (SceneMan.SceneWidth - 100) then
			return false
		end
	end

	for x = pos.X, pos.X + width, checkInterval do
		local trace = Vector(0, SceneMan.SceneHeight)
		local endPos = Vector(0, 0)
		local hitSomething = SceneMan:CastTerrainPenetrationRay(Vector(x, 0), trace, endPos, 1, 0)
		if hitSomething then
			if endPos.Y < minVertSpaceNeeded then
				return false
			end
		else
			return false
		end
	end

	return true
end



------------------------------
------------------------------
-- Capture zone functions
------------------------------
------------------------------

function War:SetupNewCaptureZone()
	-- Find a random point on the map that is:
	-- not too close to the edge (on wrapped maps)
	-- and has enough open vertical space
	local newCaptureZone = {}

	local shuffledMap = War:ShuffleTable(self.Map)

	for _, location in pairs(shuffledMap) do
		if location.IsValidObjective then
			-- Check if we are too close to the current capture zone
			local tooCloseToOtherZone = false
			local minDistanceBetweenDropZones = math.min((SceneMan.SceneWidth / 6), 500)
			if self.GameState.CaptureZone ~= nil then
				local distanceToObjective = SceneMan:ShortestDistance(location.Pos, self.GameState.CaptureZone.Pos, SceneMan.SceneWrapsX).Magnitude
				if distanceToObjective < minDistanceBetweenDropZones then
					tooCloseToOtherZone = true
				end
			end

			if not tooCloseToOtherZone then
				newCaptureZone.Pos = location.Pos
				break
			end
		end
	end

	-- If no valid zones with right distance was found, try again ignoring distance
	if newCaptureZone.Pos == nil then
		for _, location in pairs(shuffledMap) do
			if location.IsValidObjective then
				newCaptureZone.Pos = location.Pos
				break
			end
		end
	end

	-- If no valid zones were found, pick a random one
	if newCaptureZone.Pos == nil then
		newCaptureZone.Pos = Vector(War:GetRandomScenePosX(edgeLimit), -50)
		local groundLevel = Vector(0, 0)
		SceneMan:CastTerrainPenetrationRay(newCaptureZone.Pos, Vector(0, SceneMan.SceneHeight), groundLevel, 1, 0)
		newCaptureZone.Pos = groundLevel
	end

	-- Cast x = 8 rays around point, move to as far from each ray end as possible
	local numRays = 16
	local angleBetweenRays = (math.pi * 2) / numRays
	local totalPos = Vector(0, 0)
	for i = 0, numRays - 1 do
		local angle = angleBetweenRays * i
		local rayDir = Vector(math.cos(angle), math.sin(angle)) * (self.CaptureZoneDiameter)
		local hitPos = Vector(0, 0)
		SceneMan:CastTerrainPenetrationRay(newCaptureZone.Pos, rayDir, hitPos, 1, 0)
		totalPos = totalPos + hitPos
	end

	-- Find center of all ray hits
	newCaptureZone.Pos = Vector(totalPos.X / numRays, totalPos.Y / numRays)

	-- Ensure the point is 25px above ground
	local groundLevel = Vector(0, 0)
	SceneMan:CastTerrainPenetrationRay(newCaptureZone.Pos, Vector(0, SceneMan.SceneHeight), groundLevel, 1, 0)
	newCaptureZone.Pos = groundLevel - Vector(0, 25)

	-- Capture zone property setup
	newCaptureZone.State = "Contested"

	newCaptureZone.OwningTeam = -1
	newCaptureZone.TimeToControl = 10 -- seconds
	newCaptureZone.TimeToCapture = 60 -- seconds
	newCaptureZone.CurrentProgress = 0
	newCaptureZone.SavedTeamCaptureProgress = {}
	-- How long before the next zone is created after this one is captured
	newCaptureZone.LingerTime = 15000 -- 15s
	newCaptureZone.LingerTimer = Timer()

	newCaptureZone.TeamsPresent = {}
	newCaptureZone.NumTeamsPresent = 0
	newCaptureZone.TeamControlTime = {}
	for _, team in pairs(self.GameState.ActiveTeams) do
		newCaptureZone.TeamControlTime[team] = 0
		newCaptureZone.SavedTeamCaptureProgress[team] = 0
	end

	-- Timer to create new zone if never captured
	newCaptureZone.DecayTimer = Timer()
	newCaptureZone.DecayTime = 240000 -- 240s/4m

	return newCaptureZone
end



------------------------------
------------------------------
-- Upcoming wave generation
------------------------------
------------------------------

function War:PrepareUpcomingWave(team, firstWave)
	local newWave = War:GenerateWaveSettings(team, firstWave)

	table.insert(self.GameState.UpcomingWaves, newWave)
end

function War:GenerateWaveSettings(team, firstWave)
	local previousWave = self.GameState.UpcomingWaves[#self.GameState.UpcomingWaves]
	local newWave = {}
	newWave.Team = team
	newWave.Tech = War:GetTeamTechName(team)
	if newWave.Tech == "-All-" then
		if #self.UnusedFactions > 0 then
			local randomFaction = self.UnusedFactions[math.random(1, #self.UnusedFactions)]
			newWave.Tech = randomFaction.FileName
		else
			newWave.Tech = War:GetFallbackTeamTech(team)
		end
	end
	if newWave.Tech == nil or newWave.Tech == "" then
		newWave.Tech = War:GetFallbackTeamTech(team)
	end
	newWave.WaveTimer = Timer()
	newWave.GoldMultiplier = 1
	if team == -1 then
		newWave.WaveType = "Mercenary"
	elseif self.Config.DoSpecialistWaves ~= "Yes" then
		newWave.WaveType = "Normal"
	else
		newWave.WaveType = War:GetRandomWaveType(team, newWave.Tech)
	end

	-- Drop a # seconds after the previous wave
	newWave.TimeToDrop = self.BaseSpawnTime + (math.random(self.RandomSpawnVariation) - self.RandomSpawnVariation / 2)
	if firstWave then
		newWave.TimeToDrop = 7500
		newWave.WaveType = "Normal"
	end

	-- Reduce time for special event
	if self.GameState.Events.OngoingEventType == "FasterDrops" then
		newWave.TimeToDrop = newWave.TimeToDrop * 0.6
	end

	-- Add previous wave time
	if previousWave ~= nil then
		newWave.TimeToDrop = newWave.TimeToDrop + (previousWave.TimeToDrop - previousWave.WaveTimer.ElapsedSimTimeMS)
	end

	-- Mercenaries use random unused faction (including mods)
	if newWave.WaveType == "Mercenary" then
		if #self.UnusedFactions > 0 then
			local mercenary = self.UnusedFactions[math.random(1, #self.UnusedFactions)]
			newWave.Tech = mercenary.FileName
			newWave.MercenaryName = mercenary.Name
		elseif newWave.Tech == nil or newWave.Tech == "" or (newWave.Tech ~= "-All-" and self.AllFactions[newWave.Tech] == nil) then
			newWave.Tech = War:GetFallbackTeamTech(team)
		end
	end

	newWave.DropZoneSelected = false
	newWave.DropZone = Vector(0, 0)
	newWave.MarkerPos = Vector(0, 0)

	return newWave
end

function War:GetDropZoneLocation(wave)
	local previousWave = nil
	if wave.Team == -1 and #self.GameState.UpcomingWaves > 0 then
		-- If invasion event, use next wave instead of last
		previousWave = self.GameState.UpcomingWaves[1].MarkerPos
	else
		previousWave = self.GameState.PreviousWavePos
	end

	-- Shuffle the map locations
	local shuffledMap = War:ShuffleTable(self.Map)

	-- Pick the first valid one that is not too close to enemy actors, the previous zone, or the objective
	for _, location in pairs(shuffledMap) do
		if location.IsValidLanding then
			local skipLocation = false
			-- Min distance is 1 / (#teams + 1) of map width, min CaptureZoneDiameter, capped at 500px
			local minDistanceBetweenDropZones = math.min(500, math.max((SceneMan.SceneWidth / (#self.GameState.ActiveTeams + 1)), self.CaptureZoneDiameter))
			-- For objective, min distance is lower of 4 * CaptureZoneDiameter or SceneWidth / 8
			local minDistanceToObjective = math.min(SceneMan.SceneWidth / 8, self.CaptureZoneDiameter * 4)

			if previousWave ~= nil and not skipLocation then
				local distanceBetweenZones = SceneMan:ShortestDistance(location.Pos, previousWave, SceneMan.SceneWrapsX).Magnitude
				if distanceBetweenZones < minDistanceBetweenDropZones then
					skipLocation = true
				end
			end

			if self.GameState.CaptureZone ~= nil and not skipLocation then
				local distanceToObjective = SceneMan:ShortestDistance(location.Pos, self.GameState.CaptureZone.Pos, SceneMan.SceneWrapsX).Magnitude
				if distanceToObjective < minDistanceToObjective then
					skipLocation = true
				end
			end

			-- Must not be within 200px of an enemy actor
			local minDistanceFromActors = 5000 -- same as 500px of air
			if not skipLocation then
				for actor in MovableMan.Actors do
					if actor ~= nil and not actor:IsDead() and actor.Team ~= wave.Team and actor:HasObjectInGroup("Actors") and not actor:HasObjectInGroup("Brains") then
						local distanceFromLoc = SceneMan:CastStrengthSumRay(location.Pos, actor.Pos, 0, rte.airID)
						local rawDistBetween = SceneMan:ShortestDistance(location.Pos, actor.Pos, SceneMan.SceneWrapsX).Magnitude
						-- Use raw distance for minimum
						distanceFromLoc = math.max(distanceFromLoc, rawDistBetween * 10)

						if distanceFromLoc < minDistanceFromActors then
							skipLocation = true
							break
						end
					end
				end
			end

			if skipLocation == false then
				wave.DropZoneSelected = true
				wave.DropZone = Vector(location.Pos.X, -50)
				wave.MarkerPos = Vector(0, 0)
				SceneMan:CastTerrainPenetrationRay(Vector(wave.DropZone.X, 10), Vector(0, SceneMan.SceneHeight), wave.MarkerPos, 1, 0)
				return
			end
		end
	end

	-- If no valid zones with right distance were found, just pick the first valid one
	for _, location in pairs(self.Map) do
		if location.IsValidLanding then
			wave.DropZoneSelected = true
			wave.DropZone = Vector(location.Pos.X, -50)
			wave.MarkerPos = Vector(0, 0)
			SceneMan:CastTerrainPenetrationRay(Vector(wave.DropZone.X, 10), Vector(0, SceneMan.SceneHeight), wave.MarkerPos, 1, 0)
			return
		end
	end

	-- If no valid zones were found, pick a random one
	wave.DropZoneSelected = true
	wave.DropZone = Vector(War:GetRandomScenePosX(math.min(SceneMan.SceneWidth / 4, 300)), -50)
	wave.MarkerPos = Vector(0, 0)
	SceneMan:CastTerrainPenetrationRay(Vector(wave.DropZone.X, 10), Vector(0, SceneMan.SceneHeight), wave.MarkerPos, 1, 0)
end

function War:GetRandomWaveType(team, tech)
	local waveWeights = {}
	waveWeights["Gunslinger"] = tonumber(self.Config.SpecialistWeightGunslinger)--10
	waveWeights["Orbital Drop"] = tonumber(self.Config.SpecialistWeightOrbitalDrop)--10
	waveWeights["Heavy Weapons"] = tonumber(self.Config.SpecialistWeightHeavyWeapons)--10
	waveWeights["Mecha"] = tonumber(self.Config.SpecialistWeightMecha)--10
	waveWeights["Mercenary"] = tonumber(self.Config.SpecialistWeightMercenary)--10
	waveWeights["Engineer"] = tonumber(self.Config.SpecialistWeightEngineer)--5
	waveWeights["Sniper"] = tonumber(self.Config.SpecialistWeightSniper)--5
	waveWeights["Grenadier"] = tonumber(self.Config.SpecialistWeightGrenadier)--10
	waveWeights["Close Quarters"] = tonumber(self.Config.SpecialistWeightCQB)--10

	local faction = self.AllFactions[tech] or self.AllFactions["-All-"]

	-- Remove mercenary if this is an "-All-" team
	if War:GetTeamTechName(team) == "-All-" then
		waveWeights["Mercenary"] = 0
	end

	-- Remove Mecha for techs with crab ratio of 0
	local techID = (tech ~= nil and tech ~= "") and PresetMan:GetModuleID(tech) or -1
	if War:GetCrabToHumanSpawnRatio(techID) == 0 then
		waveWeights["Mecha"] = 0
	end

	-- Remove orbital drop if faction only has crates
	if not faction.HasDropship and not faction.HasDropship and faction.HasCrate then
		waveWeights["Orbital Drop"] = 0
	end

	local normalOffset = 0
	-- Remove special weapons waves for techs without them
	-- Add their weight to Normal to not throw off balance
	if not faction.HasSniper then
		normalOffset = normalOffset + waveWeights["Sniper"]
		waveWeights["Sniper"] = 0
	end
	if not faction.HasExplosive then
		normalOffset = normalOffset + waveWeights["Grenadier"]
		waveWeights["Grenadier"] = 0
	end
	if not faction.HasCQB then
		normalOffset = normalOffset + waveWeights["Close Quarters"]
		waveWeights["Close Quarters"] = 0
	end

	-- Get total weight to set Normal
	local totalWeight = 0
	for _, weight in pairs(waveWeights) do
		totalWeight = totalWeight + weight
	end

	-- Chance of a "normal" wave should be 1/2
	waveWeights["Normal"] = (totalWeight * tonumber(self.Config.RatioNormalToSpecialist)) + normalOffset

	return War:RandomWeightedSelection(waveWeights, "Normal")
end

function War:GetWaveTypeSettings(waveType, tech)
	local techID = (tech ~= nil and tech ~= "") and PresetMan:GetModuleID(tech) or -1
	local settings = {
		mechaChance = War:GetCrabToHumanSpawnRatio(techID),
		heavyActorChance = 0.2,
		primaryWeaponChance = 1,
		sniperChance = 0,
		explosiveWeaponChance = 0,
		cqbWeaponChance = 0,
		baseActorHeavyWeaponChance = 0.2,
		heavyActorHeavyWeaponChance = 0.65,
		secondaryWeaponChance = 0.3,
		shieldChance = 0.1,
		dualWieldChance = 0.05,
		explosiveChance = 0.25,
		explosiveLimit = 1,
		medikitChance = 0.15,
		diggerChance = 0.22,
		baseDiggerChance = 0.5,
		constructorChance = 0,
		toolChance = 0,
		toolLimit = 0
	}

	if waveType == "Normal" then
		-- No changes
	end

	if waveType == "Gunslinger" then
		settings.mechaChance = 0
		settings.primaryWeaponChance = 0
		settings.secondaryWeaponChance = 1
		settings.shieldChance = 0.35
		settings.dualWieldChance = 1
	end

	if waveType == "Orbital Drop" then
		-- No changes
	end

	if waveType == "Heavy Weapons" then
		settings.heavyActorChance = 0.4
		settings.baseActorHeavyWeaponChance = 0.5
		settings.heavyActorHeavyWeaponChance = 0.8
		settings.explosiveChance = 0.35
	end

	if waveType == "Mecha" then
		settings.mechaChance = 0.75
	end

	if waveType == "Mercenary" then
		-- No changes
	end

	if waveType == "Engineer" then
		settings.primaryWeaponChance = 0.4
		settings.secondaryWeaponChance = 1
		settings.explosiveChance = 0.8
		settings.diggerChance = 1
		settings.baseDiggerChance = 0.75
		settings.constructorChance = 0.35
		settings.toolChance = 0.5
		settings.toolLimit = 2
	end

	if waveType == "Sniper" then
		settings.sniperChance = 0.9
		settings.secondaryWeaponChance = 0.9
		settings.shieldChance = 0
		settings.dualWieldChance = 0
		settings.explosiveLimit = 1
	end

	if waveType == "Grenadier" then
		settings.explosiveWeaponChance = 0.8
		settings.secondaryWeaponChance = 0.9
		settings.explosiveChance = 0.4
		settings.explosiveLimit = 3
	end

	if waveType == "Close Quarters" then
		settings.cqbWeaponChance = 0.8
	end

	return settings
end

function War:AllTeamsGoldValue()
	-- Count up gold value of all actors and craft on each team
	local teamGold = {}
	for _, team in pairs(self.GameState.ActiveTeams) do
		teamGold[team] = 0
		for actor in MovableMan.Actors do
			if actor.Team == team and not actor:IsDead() then
				teamGold[team] = teamGold[team] + actor:GetTotalValue(0, 1, 1)
				-- If craft, subtract own cost
				if IsACDropShip(actor) or IsACRocket(actor) then
					teamGold[team] = teamGold[team] - actor:GetGoldValue(0, 1, 1)
				end
			end
		end
	end

	return teamGold
end

function War:AllTeamsRelativePower()
	local teamGold = War:AllTeamsGoldValue()

	-- Total gold
	local totalGold = 0
	for _, gold in pairs(teamGold) do
		totalGold = totalGold + gold
	end

	-- Power percentages
	local teamPowers = {}
	for _, team in pairs(self.GameState.ActiveTeams) do
		if totalGold == 0 then
			teamPowers[team] = 0
		else
			teamPowers[team] = teamGold[team] / (totalGold / self.GameState.NumTeams)
		end
	end

	return teamPowers
end

function War:DetermineRelativeGoldMultiplier(wave)
	-- Unaligned wave doesn't do this
	if wave.Team == -1 then
		return
	end

	-- Determine gold funds multiplier
	local teamGoldValues = War:AllTeamsGoldValue()
	-- Get average value of other teams
	local averageGoldValue = 0
	for _, team in pairs(self.GameState.ActiveTeams) do
		if team ~= wave.Team then
			averageGoldValue = averageGoldValue + teamGoldValues[team]
		end
	end
	averageGoldValue = averageGoldValue / (self.GameState.NumTeams - 1)

	-- Gold multiplier is the ratio of the team's gold value to the average, limited to 0.5-2.0
	local maxMultiplier = 2.0
	local minMultiplier = 0.25
	wave.GoldMultiplier = wave.GoldMultiplier * math.max(math.min(averageGoldValue / teamGoldValues[wave.Team], maxMultiplier), minMultiplier)

	-- Add catchup multiplier
	wave.GoldMultiplier = wave.GoldMultiplier * War:GetTeamCatchupMultiplier(wave.Team)
end

function War:GetTeamCatchupMultiplier(team)
	-- Add a "catchup" multiplier if the team is doing poorly
	-- Only start doing this after first [team #] points are scored
	local totalTeamPoints = 0
	local leaderPoints = 0
	for _, xTeam in pairs(self.GameState.ActiveTeams) do
		totalTeamPoints = totalTeamPoints + self.GameState.TeamPoints[xTeam]
		if self.GameState.TeamPoints[xTeam] > leaderPoints then
			leaderPoints = self.GameState.TeamPoints[xTeam]
		end
	end

	local multiplier = 1.0
	if totalTeamPoints > #self.GameState.ActiveTeams then
		multiplier = 1.0 + (1.0 - (self.GameState.TeamPoints[team] / leaderPoints)) * 1.0
	end

	multiplier = math.min(multiplier, 1.75) -- Cap at 1.75x multiplier

	return multiplier
end



------------------------------
------------------------------
-- Functions for wave deployment
------------------------------
------------------------------

function War:DeployNextWave(wave)
	-- Update gold multiplier based on average team gold
	War:DetermineRelativeGoldMultiplier(wave)

	local remainingFunds = wave.GoldMultiplier * self.BaseWaveFunds

	-- Apply event budget boost
	if self.GameState.Events.OngoingEventType == "BoostBudget" then
		remainingFunds = remainingFunds * 1.5
	end

	War:DeployReinforcements(wave, remainingFunds)
end

function War:DeployReinforcements(wave, initialFunds)
	local remainingFunds
	remainingFunds = initialFunds

	local tech = wave.Tech
	if tech == nil or tech == "" or tech == "-Random-" or (tech ~= "-All-" and (self.AllFactions == nil or self.AllFactions[tech] == nil)) then
		tech = War:GetTeamTechName(wave.Team)
	end
	if tech == nil or tech == "" then
		tech = War:GetFallbackTeamTech(wave.Team)
	end
	wave.Tech = tech

	local reinforcements = {}

	-- Generate reinforcements until out of funds
	while remainingFunds > 0 do
		local reinforceCraft = War:GetRandomCraft(tech, wave.WaveType)
		if reinforceCraft == nil then
			break
		end
		reinforceCraft.Team = wave.Team
		-- First craft is always free to make sure at least one is deployed
		if #reinforcements ~= 0 then
			-- For purpose of budget, craft are 1/4 normal cost (they are leaving battle anyway)
			remainingFunds = remainingFunds - (reinforceCraft:GetTotalValue(0, 1, 1) * 0.25)
		end
		reinforceCraft.AIMode = Actor.AIMODE_DELIVER

		local craftMaxInventoryMass = reinforceCraft.MaxInventoryMass
		if craftMaxInventoryMass < 0 then
			craftMaxInventoryMass = math.huge
		elseif craftMaxInventoryMass < 1 then
			craftMaxInventoryMass = reinforceCraft.InventoryMass + 400 -- MaxInventoryMass not defined
		end

		local numPassengers = 0
		local attempts = 0
		while
			remainingFunds > 0
			and reinforceCraft.MaxPassengers > numPassengers
			and craftMaxInventoryMass > reinforceCraft.InventoryMass
		do
			local passenger = War:GenerateRandomInfantry(wave.Team, tech, wave.WaveType)
			local newMass = reinforceCraft.InventoryMass + passenger.Mass
			local add = true

			if numPassengers > 0 and craftMaxInventoryMass < newMass then
				-- If the next passenger would exceed the max inventory mass, stop adding passengers
				attempts = attempts + 1
				add = false
				if attempts > 10 then
					-- If we tried too many times, stop adding passengers
					break
				end
			end

			if passenger ~= nil and add then
				reinforceCraft:AddInventoryItem(passenger)
				remainingFunds = remainingFunds - passenger:GetTotalValue(0, 1, 1)
				numPassengers = numPassengers + 1
			end
		end

		if numPassengers > 0 then
			table.insert(reinforcements, reinforceCraft)
		end
	end

	-- Get index of area the drop zone is in
	local dropZoneAreaIndex = math.floor(wave.DropZone.X / self.CraftDeploymentAreaSpacing) + 1
	local nextLeftArea = dropZoneAreaIndex
	local nextRightArea = dropZoneAreaIndex
	local firstCraft = true
	local direction = 1 -- 1 = right, -1 = left

	-- Add a random variation to placement within areas
	local placementVariation = math.random(self.CraftDeploymentAreaSpacing * 2) - self.CraftDeploymentAreaSpacing

	-- Place generated craft
	for _, reinforceCraft in pairs(reinforcements) do
		local spaceRequired = reinforceCraft.Diameter + 20
		local areaCount = math.floor(spaceRequired / self.CraftDeploymentAreaSpacing) + 1 -- number of areas needed
		local leftAreaOffset = math.floor((areaCount - 1) / 2)
		local rightAreaOffset = math.ceil((areaCount - 1) / 2)

		local craftAreaIndex = 1 -- center area index for craft placement
		if firstCraft then
			craftAreaIndex = dropZoneAreaIndex
		else
			if direction == 1 then
				craftAreaIndex = nextRightArea + leftAreaOffset
			else
				craftAreaIndex = nextLeftArea - rightAreaOffset
			end
		end

		local hitMapEdge = false
		local nextLeftCheck = nextLeftArea
		local nextRightCheck = nextRightArea
		local canPlaceCraft = true

		while not War:AllCraftDeploymentAreasAreValid(craftAreaIndex - leftAreaOffset, areaCount) do
			-- get next valid area in current direction
			-- if invalid, "bounce" back and forth until a valid area is found
			-- when a map edge is hit, stop bouncing and continue in the other direction

			-- if nowrap and out of bounds, switch direction
			if not SceneMan.SceneWrapsX then
				if direction == 1 and (craftAreaIndex + rightAreaOffset) > #self.CraftDeploymentAreas then
					if hitMapEdge then
						canPlaceCraft = false
						break
					end

					direction = -1
					hitMapEdge = true
					craftAreaIndex = nextLeftCheck - rightAreaOffset
				elseif direction == -1 and (craftAreaIndex - leftAreaOffset) < 1 then
					if hitMapEdge then
						canPlaceCraft = false
						break
					end

					direction = 1
					hitMapEdge = true
					craftAreaIndex = nextRightCheck + leftAreaOffset
				end
			else
				-- Wrap around
				if craftAreaIndex < 1 then
					craftAreaIndex = #self.CraftDeploymentAreas + craftAreaIndex
				elseif craftAreaIndex > #self.CraftDeploymentAreas then
					craftAreaIndex = craftAreaIndex - #self.CraftDeploymentAreas
				end
			end

			if not War:AllCraftDeploymentAreasAreValid(craftAreaIndex - leftAreaOffset, areaCount) then
				-- Switch direction
				if not hitMapEdge then
					-- save next left/right check positions
					if direction == 1 then
						nextRightCheck = craftAreaIndex - leftAreaOffset + 1
						craftAreaIndex = nextLeftCheck - rightAreaOffset
					else
						nextLeftCheck = craftAreaIndex + rightAreaOffset - 1
						craftAreaIndex = nextRightCheck + leftAreaOffset
					end
					direction = direction * -1
				else
					-- Move to next area in the chosen direction
					if direction == 1 then
						craftAreaIndex = craftAreaIndex + 1
					else
						craftAreaIndex = craftAreaIndex - 1
					end
				end
			end
		end

		if canPlaceCraft then
			-- Mark next left/right area for next craft
			if firstCraft then
				nextRightArea = craftAreaIndex + rightAreaOffset + 1
				nextLeftArea = craftAreaIndex - leftAreaOffset - 1
				firstCraft = false
			else
				if direction == 1 then
					nextRightArea = craftAreaIndex + rightAreaOffset + 1
				else
					nextLeftArea = craftAreaIndex - leftAreaOffset - 1
				end
			end

			-- Swap direction for next craft
			direction = direction * -1

			-- place craft in center of areas plus random variation
			local areaSize = areaCount * self.CraftDeploymentAreaSpacing
			local craftPos = War:GetDeploymentArea(craftAreaIndex - leftAreaOffset).PosX + (areaSize / 2) + placementVariation
			if SceneMan.SceneWrapsX then
				craftPos = craftPos % SceneMan.SceneWidth
			end
			reinforceCraft.Pos = Vector(craftPos, -50)
			MovableMan:AddActor(reinforceCraft)
		end
	end
end

function War:GetDeploymentArea(index)
	if index < 1 then
		return self.CraftDeploymentAreas[#self.CraftDeploymentAreas + index]
	elseif index > #self.CraftDeploymentAreas then
		return self.CraftDeploymentAreas[index - #self.CraftDeploymentAreas]
	else
		return self.CraftDeploymentAreas[index]
	end
end

function War:AllCraftDeploymentAreasAreValid(start, num)
	-- Check if all craft deployment areas from start to start + num are valid
	local index = start
	for i = 1, num do
		if SceneMan.SceneWrapsX then
			if index > #self.CraftDeploymentAreas then
				index = index - #self.CraftDeploymentAreas
			elseif index < 1 then
				index = #self.CraftDeploymentAreas + index
			end
		else
			if index > #self.CraftDeploymentAreas or index < 1 then
				return false
			end
		end
		if not self.CraftDeploymentAreas[index].IsValid then
			return false
		end
		index = index + 1
	end

	return true
end

function War:GetRandomCraft(tech, waveType)
	local craftWeights = {}

	if tech == nil or tech == "" or tech == "-Random-" or (tech ~= "-All-" and (self.AllFactions == nil or self.AllFactions[tech] == nil)) then
		tech = War:GetFallbackTeamTech(nil)
	end
	local faction = self.AllFactions[tech] or self.AllFactions["-All-"]
	if faction.HasCrate or self.Config.UseModCraftOnly ~= "Yes" then
		craftWeights["Crate"] = 1
	end
	if faction.HasRocket or self.Config.UseModCraftOnly ~= "Yes" then
		craftWeights["Rocket"] = 2
	end
	if faction.HasDropship or self.Config.UseModCraftOnly ~= "Yes" then
		craftWeights["Dropship"] = 2
	end

	-- On orbital drop, uses vanilla crate if necessary
	if waveType == "Orbital Drop" then
		craftWeights["Crate"] = 1
		craftWeights["Rocket"] = 0
		craftWeights["Dropship"] = 0
	end

	local craft = War:RandomWeightedSelection(craftWeights, "Dropship")

	if craft == "Crate" then
		return RandomACRocket("Craft - Crates", tech)
	elseif craft == "Rocket" then
		return RandomACRocket("Craft", tech)
	elseif craft == "Dropship" then
		return RandomACDropShip("Craft", tech)
	end
end

function War:GenerateRandomInfantry(team, tech, waveType)
	local actor = nil
	local actorType = nil
	local item = nil

	local waveSettings = War:GetWaveTypeSettings(waveType, tech)

	-- Generate an Actor
	if math.random() <= waveSettings.mechaChance then
		actor = RandomACrab("Actors - Mecha", tech)
		actorType = "Mecha"
	elseif math.random() < waveSettings.heavyActorChance then
		actor = RandomAHuman("Actors - Heavy", tech)
		actorType = "Heavy"
		if actor == nil or actor.PresetName == "Green Dummy" then
			actor = RandomAHuman("Actors - Light", tech)
			actorType = "Light"
		end
	else
		actor = RandomAHuman("Actors - Light", tech)
		actorType = "Light"
	end

	if actor == nil or actor.PresetName == "Green Dummy" then
		actor = RandomAHuman("Actors", tech)
		actorType = "Light"
	end

	-- Equip AHuman actors
	if actor and actorType ~= "Mecha" then
		-- Primary weapons
		if math.random() < waveSettings.primaryWeaponChance then
			-- Chance for a different weapon types, higher chance for heavy for heavy actors
			if (actorType == "Heavy") then
				if math.random() < waveSettings.sniperChance then
					item = RandomHDFirearm("Weapons - Sniper", tech)
				elseif math.random() < waveSettings.explosiveWeaponChance then
					item = RandomHDFirearm("Weapons - Explosive", tech)
				elseif math.random() < waveSettings.cqbWeaponChance then
					item = RandomHDFirearm("Weapons - CQB", tech)
				elseif math.random() < waveSettings.heavyActorHeavyWeaponChance then
					item = RandomHDFirearm("Weapons - Heavy", tech)
				else
					item = RandomHDFirearm("Weapons - Light", tech)
				end
			else
				if math.random() < waveSettings.sniperChance then
					item = RandomHDFirearm("Weapons - Sniper", tech)
				elseif math.random() < waveSettings.explosiveWeaponChance then
					item = RandomHDFirearm("Weapons - Explosive", tech)
				elseif math.random() < waveSettings.cqbWeaponChance then
					item = RandomHDFirearm("Weapons - CQB", tech)
				elseif math.random() < waveSettings.baseActorHeavyWeaponChance then
					item = RandomHDFirearm("Weapons - Heavy", tech)
				else
					item = RandomHDFirearm("Weapons - Light", tech)
				end
			end

			if item ~= nil then
				actor:AddInventoryItem(item)
			else
				-- Just in case the weapon groups are not set up properly
				item = RandomHDFirearm("Weapons - Primary", tech)
				if item ~= nil then
					actor:AddInventoryItem(item)
				else
					item = RandomHDFirearm("Weapons", tech)
					if item ~= nil then
						actor:AddInventoryItem(item)
						-- Just give up now - we are already lost...
					end
				end
			end
		end

		-- Secondary weapons
		if math.random() < waveSettings.secondaryWeaponChance then
			item = RandomHDFirearm("Weapons - Secondary", tech)
			if item ~= nil and War:ItemIsValid(actor, item) then
				actor:AddInventoryItem(item)
			end

			-- Probability to give a shield
			if item ~= nil and War:ItemIsValid(actor, item) and math.random() < waveSettings.shieldChance and ToHeldDevice(item):IsOneHanded() then
				item = RandomHeldDevice("Shields", tech)
				if item ~= nil and War:ItemIsValid(actor, item) then
					actor:AddInventoryItem(item)
				end
			-- Probability to dual wield
			elseif item ~= nil and War:ItemIsValid(actor, item) and ToHeldDevice(item):IsDualWieldable() and math.random() < waveSettings.dualWieldChance then
				item = CreateHDFirearm(item.PresetName, tech)
				if item ~= nil and War:ItemIsValid(actor, item) then
					actor:AddInventoryItem(item)
				end
			end
		end

		-- Probability to give an explosive
		local explosives = 0
		while (explosives < waveSettings.explosiveLimit and math.random() < waveSettings.explosiveChance) do
			item = RandomTDExplosive("Bombs - Grenades", tech)
			if item ~= nil and War:ItemIsValid(actor, item) then
				actor:AddInventoryItem(item)
			end
			explosives = explosives + 1
		end

		-- Probability to give a medikit
		if math.random() < waveSettings.medikitChance then
			item = CreateHDFirearm("Medikit", tech)
			if item ~= nil and War:ItemIsValid(actor, item) then
				actor:AddInventoryItem(item)
			end
		end

		-- Probability to give a digger
		if math.random() < waveSettings.diggerChance then
			local diggerTech = tech
			if math.random() < waveSettings.baseDiggerChance then
				diggerTech = "Base.rte"
			end
			item = RandomHDFirearm("Tools - Diggers", diggerTech)
			if item ~= nil and War:ItemIsValid(actor, item) then
				actor:AddInventoryItem(item)
			end
		end

		-- Probability to give a Constructor (Engineer wave)
		if waveSettings.constructorChance > 0 and math.random() < waveSettings.constructorChance then
			item = CreateHDFirearm("Constructor", "Base.rte")
			if item ~= nil then
				-- The generic cost cap is 3x the actor's base value; a dedicated Engineer wave always carries
				-- a digger already, so allow the 100 gold Constructor rather than rejecting it on cheap actors.
				if waveSettings.diggerChance >= 1 or War:ItemIsValid(actor, item) then
					actor:AddInventoryItem(item)
				end
			end
		end

		-- Probability to give a random tool
		local tools = 0
		while (tools < waveSettings.toolLimit and math.random() < waveSettings.toolChance) do
			item = RandomHeldDevice("Tools", tech)
			if item ~= nil and War:ItemIsValid(actor, item) then
				actor:AddInventoryItem(item)
			end
			tools = tools + 1
		end
	end

	actor.AIMode = Actor.AIMODE_BRAINHUNT
	actor.Team = team

	if team == -1 then
		actor:SetNumberValue("AISkill", 100);
	end

	return actor
end

function War:ItemIsValid(actor, item)
	local isValid = true
	-- Do not allow mass to exceed actor limit
	isValid = not War:ItemExceedsActorMassLimit(actor, item)

	-- Do not equip an actor with more than 2x their cost (3x including base actor cost)
	local actorBaseCost = actor:GetGoldValue(0, 1, 1)
	local currentTotalCost = actor:GetTotalValue(0, 1, 1)
	if currentTotalCost + item:GetGoldValue(0, 1, 1) > actorBaseCost * (self.Config.ActorInventoryCostRatio + 1.0) then
		isValid = false
	end

	return isValid
end

function War:ItemExceedsActorMassLimit(actor, item)
	-- Check if the item exceeds the actor's mass limit
	if actor.MaxInventoryMass < 0 then
		return false -- No mass limit
	end

	local newMass = actor.InventoryMass + item.Mass
	if newMass > actor.MaxInventoryMass then
		return true -- Item exceeds mass limit
	else
		return false -- Item is within mass limit
	end
end



------------------------------
------------------------------
-- Utility Functions
------------------------------
------------------------------

function War:GetRandomScenePosX(edgeLimit)
	local edgeLimit = edgeLimit or 0
	if not SceneMan.SceneWrapsX then
		return ((math.random() * (SceneMan.SceneWidth - edgeLimit * 2)) + (edgeLimit))
	else
		return (math.random() * (SceneMan.SceneWidth))
	end
end

function War:RandomWeightedSelection(options, default)
	-- Total weight of all options
	local totalWeight = 0
	for _, weight in pairs(options) do
		totalWeight = totalWeight + weight
	end

	-- Generate random event type
	local random = math.random(1, totalWeight)
	for option, weight in pairs(options) do
		random = random - weight
		if random <= 0 then
			return option
		end
	end

	if default == nil then
		return ""
	else
		return default
	end
end

function WarPieSliceActivation(pieMenuOwner, pieMenu, pieSlice)
	local activity = ActivityMan:GetActivity()
	if activity then
		if pieSlice.PresetName == "HideHUD" then
			activity:SendMessage("EndlessWar_ToggleHUD", pieMenuOwner:GetController().Player)
		elseif pieSlice.PresetName == "DebugSpawnWave" then
			activity:SendMessage("EndlessWar_DebugSpawnWave", pieMenuOwner:GetController().Player)
		elseif pieSlice.PresetName == "DebugStartNextEvent" then
			activity:SendMessage("EndlessWar_DebugStartNextEvent", pieMenuOwner:GetController().Player)
		elseif pieSlice.PresetName == "DebugShowMap" then
			activity:SendMessage("EndlessWar_ToggleDebugMap", pieMenuOwner:GetController().Player)
		end
	end
end



------------------------------
------------------------------
-- Activity Message Functions
------------------------------
------------------------------

function War:OnGlobalMessage(message, object)
	self:HandleMessage(message, object);
end

function War:OnMessage(message, object)
	self:HandleMessage(message, object);
end

function War:HandleMessage(message, object)
	if message == "EndlessWar_ToggleHUD" then
		local player = object
		-- Toggle HUD for the player
		self.Controls.HideHUD.Value[player] = not self.Controls.HideHUD.Value[player]
	elseif message == "EndlessWar_DebugSpawnWave" then
		-- Debug spawn a wave
		self.Controls.DebugSpawnWave.Value = true
	elseif message == "EndlessWar_DebugStartNextEvent" then
		-- Debug start the next event
		self.Controls.DebugStartNextEvent.Value = true
	elseif message == "EndlessWar_ToggleDebugMap" then
		-- Toggle debug map view
		self.Controls.DebugShowMap.Value = not self.Controls.DebugShowMap.Value
	end
end



------------------------------
------------------------------
-- Other Functions
------------------------------
------------------------------

function War:DebugOnlyPrint(message)
	if self.Debug then
		-- Only print if debug mode is on
		print(message)
	end
end

function War:ShuffleTable(t)
    local s = {}
    for i = 1, #t do s[i] = t[i] end
    for i = #t, 2, -1 do
        local j = math.random(i)
        s[i], s[j] = s[j], s[i]
    end
    return s
end