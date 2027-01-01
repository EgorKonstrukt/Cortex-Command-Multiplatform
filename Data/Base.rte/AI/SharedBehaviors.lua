SharedBehaviors = {};

-- Digging tunables
local AI_DIG_SWEEP_RANGE = 0.35; -- Radians swept while digging (was a hardcoded 0.5)
local AI_DIG_PROGRESS_TIMEOUT_MS = 3000; -- Give up a dig that does not advance the tunnel in this long
local AI_DIG_RETRY_COOLDOWN_MS = 5000; -- Do not immediately retry a failed/too-hard dig
local AI_TUNNEL_RETRY_INTERVAL_MS = 500; -- Minimum time between no-path tunnel raycasts
local AI_TUNNEL_RAY_LENGTH = 240; -- Max distance searched for a blocking wall when there is no path
local AI_TUNNEL_STEP = 48; -- Temporary tunnel waypoint placed this far beyond the blocking wall
local AI_CONSTRUCTOR_DIG_STRENGTH = 200; -- Matches Constructor.lua self.digStrength
local AI_DEFAULT_DIG_STRENGTH = 95; -- Legacy GoldDig fallback when Owner.DigStrength is unavailable

-- Strongest terrain the actor can destroy with what it is carrying. The Constructor harvests terrain
-- with its own script (digStrength 200) but only reports ~1 pathfinding dig strength, so account for
-- it separately when the actor carries no real Digger. Keep the 95 fallback GoldDig used previously
-- when the actor does not expose a valid DigStrength at all (real diggers report their own value).
function SharedBehaviors.GetActorDigStrength(Owner)
	local digStrength = Owner.DigStrength;
	if digStrength == nil or digStrength <= 0 then
		digStrength = AI_DEFAULT_DIG_STRENGTH;
	end
	if Owner:HasObjectInGroup("Tools - Constructors") then
		digStrength = math.max(digStrength, AI_CONSTRUCTOR_DIG_STRENGTH);
	end
	return digStrength;
end

function SharedBehaviors.GetTeamShootingSkill(team)
	local skill = 80;
	local Activ = ActivityMan:GetActivity();
	if Activ then
		-- i am fancy mathematician, doing fancy mathematics
		-- this weigh actor skill heavily towards 100
		local num = (Activ:GetTeamAISkill(team)/100);
		skill = (1 - math.pow(1 - num, 3)) * 100;
	end

	local aimSpeed, aimSkill;
	if skill >= Activity.UNFAIRSKILL then
		aimSpeed = 0.04;
		aimSkill = 0.04;
	else
		-- the AI shoot sooner and with slightly better precision
		aimSpeed = 1/(0.65/(2.9-math.exp(skill*0.01)));
		aimSkill = 1/(0.75/(3.0-math.exp(skill*0.01)));
	end
	return aimSpeed, aimSkill, skill;
end

function SharedBehaviors.ProcessAlarmEvent(AI, Owner)
	AI.AlarmPos = nil;

	local loudness, AlarmVec;
	local canSupress = not AI.flying and Owner.FirearmIsReady and Owner.EquippedItem:HasObjectInGroup("Weapons - Explosive");
	for Event in MovableMan.AlarmEvents do
		if Event.Team ~= Owner.Team then	-- caused by some other team's activities - alarming!
			loudness = Owner.AimDistance + Owner.Perceptiveness * Event.Range;
			AlarmVec = SceneMan:ShortestDistance(Owner.EyePos, Event.ScenePos, false); -- see how far away the alarm situation is
			if AlarmVec.Largest < loudness then	-- only react if the alarm is within hearing range
				-- if our relative position to the alarm location is the same, don't repeat the signal
				-- check if we have line of sight to the alarm point
				if (not AI.LastAlarmVec or SceneMan:ShortestDistance(AI.LastAlarmVec, AlarmVec, false):MagnitudeIsGreaterThan(25)) then
					AI.LastAlarmVec = AlarmVec;

					if AlarmVec.Largest < 100 then
						-- check more carfully at close range, and allow hearing of partially blocked alarm events
						if SceneMan:CastStrengthSumRay(Owner.EyePos, Event.ScenePos, 4, rte.grassID) < 100 then
							AI.AlarmPos = Vector(Event.ScenePos.X, Event.ScenePos.Y);
						end
					elseif not SceneMan:CastStrengthRay(Owner.EyePos, AlarmVec, 6, Vector(), 8, rte.grassID, true) then
						AI.AlarmPos = Vector(Event.ScenePos.X, Event.ScenePos.Y);
					end

					if AI.AlarmPos then
						Owner:SetAlarmPoint(AI.AlarmPos);
						AI:CreateFaceAlarmBehavior(Owner);
						return true;
					end
				end
			-- sometimes try to shoot back at enemies outside our view range (0.5 is the range of the brain alarm)
			elseif canSupress and Event.Range > 0.5 and PosRand() > (0.3/AI.aimSkill) and
				AlarmVec.Largest < FrameMan.PlayerScreenWidth * 1.8 and
				(not AI.LastAlarmVec or SceneMan:ShortestDistance(AI.LastAlarmVec, AlarmVec, false).Largest > 30)
			then
				-- only do this if we are facing the shortest distance to the alarm event
				local AimOwner = SceneMan:ShortestDistance(Owner.EyePos, Owner.ViewPoint, false).Normalized;
				local AlarmNormal = AlarmVec.Normalized;
				local dot = AlarmNormal.X * AimOwner.X + AlarmNormal.Y * AimOwner.Y;
				if dot > 0.2 then
					-- check LOS
					local ID = SceneMan:CastMORay(Owner.EyePos, AlarmVec, Owner.ID, Owner.IgnoresWhichTeam, rte.grassID, false, 11);
					if ID ~= rte.NoMOID then
						local FoundMO = MovableMan:GetMOFromID(ID);
						if FoundMO then
							FoundMO = FoundMO:GetRootParent();

							if not FoundMO.EquippedItem or not FoundMO.EquippedItem:HasObjectInGroup("Weapons - Explosive") then
								FoundMO = nil; -- don't shoot at without weapons or actors using tools
							end

							if FoundMO and FoundMO:GetController() and FoundMO:GetController():IsState(Controller.WEAPON_FIRE) and FoundMO.Vel.Largest < 20 then
								-- compare the enemy aim angle with the angle of the alarm vector
								local AimEnemy = SceneMan:ShortestDistance(FoundMO.EyePos, FoundMO.ViewPoint, false).Normalized;
								local dot = AlarmNormal.X * AimEnemy.X + AlarmNormal.Y * AimEnemy.Y;
								if dot < -0.5 then
									-- this actor is shooting in our direction
									AI.ReloadTimer:Reset();
									AI.TargetLostTimer:Reset();

									-- try to shoot back
									AI.UnseenTarget = FoundMO;
									AI:CreateSuppressBehavior(Owner);

									AI.AlarmPos = Event.ScenePos;
									return true;
								end
							end
						end
					else
						AI.LastAlarmVec = AlarmVec; -- don't look here again if the raycast failed
					end
				end
			end
		end
	end
end

-- look at the alarm event
function SharedBehaviors.FaceAlarm(AI, Owner, Abort)
	if AI.AlarmPos then
		local AlarmDist = SceneMan:ShortestDistance(Owner.EyePos, AI.AlarmPos, false);
		AI.AlarmPos = nil;
		for _ = 1, math.ceil(200/TimerMan.AIDeltaTimeMS) do
			AI.deviceState = AHuman.AIMING;
			if not Owner.aggressive then
				AI.lateralMoveState = Actor.LAT_STILL;
			end
			AI.Ctrl.AnalogAim = AlarmDist.Normalized;
			local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
			if _abrt then return true end
		end
	end
	return true;
end

-- find the closest enemy brain
function SharedBehaviors.BrainSearch(AI, Owner, Abort) 
	if AI.PlayerPreferredHD then
		Owner:EquipNamedDevice(AI.PlayerPreferredHD, true);
	end

	-- reuse the previous brain target for a while instead of rescanning/yielding every time
	if not AI.BrainHuntRetargetTimer then
		AI.BrainHuntRetargetTimer = Timer();
		AI.BrainHuntRetargetTimer:SetSimTimeLimitMS(15000);
	end
	if AI.BrainHuntTarget and MovableMan:IsActor(AI.BrainHuntTarget) and AI.BrainHuntTarget.Team ~= Owner.Team and AI.BrainHuntTarget:HasObjectInGroup("Brains") and not AI.BrainHuntTarget:IsDead() and not AI.BrainHuntRetargetTimer:IsPastSimTimeLimit() then
		Owner:ClearAIWaypoints();
		Owner:AddAIMOWaypoint(AI.BrainHuntTarget);
		AI:CreateGoToBehavior(Owner);
		return true;
	end

	local Brains = {};
	for Act in MovableMan.Actors do
		if Act.Team ~= Owner.Team and Act:HasObjectInGroup("Brains") then
			table.insert(Brains, Act);
		end
	end

	if #Brains < 1 then	-- no brain actors found, check if some other actor is the brain
		local GmActiv = ActivityMan:GetActivity();
		for player = Activity.PLAYER_1, Activity.MAXPLAYERCOUNT - 1 do
			if GmActiv:PlayerActive(player) and GmActiv:GetTeamOfPlayer(player) ~= Owner.Team then
				local Act = GmActiv:GetPlayerBrain(player);
				if Act and MovableMan:IsActor(Act) then
					table.insert(Brains, Act);
				end
			end
		end
	end

	if #Brains > 0 then
		if #Brains == 1 then
			if MovableMan:IsActor(Brains[1]) then
				AI.BrainHuntTarget = Brains[1];
				AI.BrainHuntRetargetTimer:SetSimTimeLimitMS(15000);
				AI.BrainHuntRetargetTimer:Reset();
				Owner:ClearAIWaypoints();
				Owner:AddAIMOWaypoint(Brains[1]);
				AI:CreateGoToBehavior(Owner);
			else
				AI.BrainHuntTarget = nil; -- cached single brain became invalid
			end
		else	-- lobotomy test
			local ClosestBrain;
			local minDist = math.huge;
			for i = 1, #Brains do
				local Act = Brains[i];
				-- measure how easy the path to the destination is to traverse
				if MovableMan:IsActor(Act) then
					Owner:ClearAIWaypoints();
					Owner:AddAISceneWaypoint(Act.Pos);
					Owner:UpdateMovePath();

					-- wait until movepath is updated
					while Owner.IsWaitingOnNewMovePath do
						local _ai, _ownr, _abrt = coroutine.yield();
						if _abrt then return true end
					end

					local OldWpt, deltaY;
					local index = 0;
					local height = 0;
					local pathLength = 0;
					local pathObstMaxHeight = 0;

					local PathDump = {}
					-- copy the MovePath to a temporary table so we can yield safely while working on the path
					for WptPos in Owner.MovePath do
						table.insert(PathDump, WptPos);
					end

					for i = 1, #PathDump do
						local Wpt = PathDump[i];
						pathLength = pathLength + 1;
						if OldWpt then
							deltaY = OldWpt.Y - Wpt.Y;
							if deltaY > 20 then	-- Wpt is more than n pixels above OldWpt in the scene
								if deltaY / math.abs(SceneMan:ShortestDistance(OldWpt, Wpt, false).X) > 1 then	-- the slope is more than 45 degrees
									height = height + (OldWpt.Y - Wpt.Y);
									pathObstMaxHeight = math.max(pathObstMaxHeight, height);
								else
									height = 0;
								end
							else
								height = 0;
							end
						end

						OldWpt = Wpt;

						if index > 20 then
							index = 0;
							local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
							if _abrt then return true end
						else
							index = index + 1;
						end
					end

					local score = pathLength * 0.55 + math.floor(pathObstMaxHeight/27) * 8;
					if score < minDist then
						minDist = score;
						ClosestBrain = Act;
					end
				end
			end

			--Owner:ClearAIWaypoints(); -- this part freezes the script when facing the opposing brain

			if MovableMan:IsActor(ClosestBrain) then
				AI.BrainHuntTarget = ClosestBrain;
				AI.BrainHuntRetargetTimer:SetSimTimeLimitMS(15000);
				AI.BrainHuntRetargetTimer:Reset();
				Owner:ClearAIWaypoints(); -- moving the function here fixes it (4zK)
				Owner:AddAIMOWaypoint(ClosestBrain);
				AI:CreateGoToBehavior(Owner);
			else
				AI.BrainHuntTarget = nil;
				return true; -- the brain we found died while we where searching, restart this behavior next frame
			end
		end
	else	-- no enemy brains left
		AI.BrainHuntTarget = nil;
		AI:CreateSentryBehavior(Owner);
	end

	return true;
end

function SharedBehaviors.Patrol(AI, Owner, Abort)
	while AI.flying or Owner.Vel:MagnitudeIsGreaterThan(4) do	-- wait until we are stationary
		return true;
	end

	if Owner.ClassName == "AHuman" then
		if AI.PlayerPreferredHD then
			Owner:EquipNamedDevice(AI.PlayerPreferredHD, true);
		elseif not Owner:EquipDeviceInGroup("Weapons - Primary", true) then
			Owner:EquipDeviceInGroup("Weapons - Secondary", true);
		end
	end

	local Free = Vector();
	local WptA, WptB;

	-- look for a path to the right
	SceneMan:CastObstacleRay(Owner.Pos, Vector(512, 0), Vector(), Free, Owner.ID, Owner.IgnoresWhichTeam, rte.grassID, 4);
	local Dist = SceneMan:ShortestDistance(Owner.Pos, Free, false);

	if Dist:MagnitudeIsGreaterThan(20) then
		Owner:ClearAIWaypoints();
		Owner:AddAISceneWaypoint(Free);
		Owner:UpdateMovePath();

		-- wait until movepath is updated
		while Owner.IsWaitingOnNewMovePath do
			local _ai, _ownr, _abrt = coroutine.yield();
			if _abrt then return true end
		end

		local PrevPos = Vector(Owner.Pos.X, Owner.Pos.Y);
		for WptPos in Owner.MovePath do
			if math.abs(PrevPos.Y - WptPos.Y) > 14 then
				break;
			end

			WptA = Vector(PrevPos.X, PrevPos.Y);
			PrevPos:SetXY(WptPos.X, WptPos.Y);
		end
	end

	-- look for a path to the left
	SceneMan:CastObstacleRay(Owner.Pos, Vector(-512, 0), Vector(), Free, Owner.ID, Owner.IgnoresWhichTeam, rte.grassID, 4);
	Dist = SceneMan:ShortestDistance(Owner.Pos, Free, false);

	if Dist:MagnitudeIsGreaterThan(20) then
		Owner:ClearAIWaypoints();
		Owner:AddAISceneWaypoint(Free);
		Owner:UpdateMovePath();

		-- wait until movepath is updated
		while Owner.IsWaitingOnNewMovePath do
			local _ai, _ownr, _abrt = coroutine.yield();
			if _abrt then return true end
		end

		local PrevPos = Vector(Owner.Pos.X, Owner.Pos.Y);
		for WptPos in Owner.MovePath do
			if math.abs(PrevPos.Y - WptPos.Y) > 14 then
				break;
			end

			WptB = Vector(PrevPos.X, PrevPos.Y);
			PrevPos:SetXY(WptPos.X, WptPos.Y);
		end
	end

	Owner:ClearAIWaypoints();
	local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
	if _abrt then return true end

	if WptA then
		Dist = SceneMan:ShortestDistance(Owner.Pos, WptA, false);
		if Dist:MagnitudeIsGreaterThan(20) then
			Owner:AddAISceneWaypoint(WptA);
		else
			WptA = nil;
		end
	end

	if WptB then
		Dist = SceneMan:ShortestDistance(Owner.Pos, WptB, false);
		if Dist:MagnitudeIsGreaterThan(20) then
			Owner:AddAISceneWaypoint(WptB);
		else
			WptB = nil;
		end
	end

	if WptA or WptB then
		AI:CreateGoToBehavior(Owner);
	else	-- no path was found
		local FlipTimer = Timer();
		FlipTimer:SetSimTimeLimitMS(3000);
		while true do
			local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
			if _abrt then return true end
			if FlipTimer:IsPastSimTimeLimit() then
				FlipTimer:Reset();
				FlipTimer:SetSimTimeLimitMS(RangeRand(2000, 5000));
				Owner.HFlipped = not Owner.HFlipped	-- turn around and try the other direction sometimes
				if PosRand() < 0.3 then
					break; -- end the behavior
				end
			end
		end
	end
	return true;
end

-- sharp aim at an area where we expect the enemy to be
function SharedBehaviors.PinArea(AI, Owner, Abort)
	if AI.OldTargetPos then
		local AlarmDist = SceneMan:ShortestDistance(Owner.EyePos, AI.OldTargetPos, false);
		for _ = 1, math.ceil(math.random(1000, 3000)/TimerMan.AIDeltaTimeMS) do
			AI.deviceState = AHuman.AIMING;
			AI.lateralMoveState = Actor.LAT_STILL;
			AlarmDist:SetXY(AlarmDist.X+RangeRand(-5,5), AlarmDist.Y+RangeRand(-5,5));
			AI.Ctrl.AnalogAim = AlarmDist.Normalized;
			local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
			if _abrt then return true end
		end
	end
	return true;
end

function SharedBehaviors.GetRealVelocity(Owner)
	-- Calculate a velocity based on our actual movement. This is because otherwise gravity falsely reports that we have a downward velocity, even if our net movement is zero.
	-- Note - we use normal delta time, not AI delta time, because PrevPos is updated per-tick (not per-AI-tick)
	return (Owner.Pos - Owner.PrevPos) / TimerMan.DeltaTimeSecs;
end

function SharedBehaviors.UpdateAverageVel(Owner, AverageVel)
	-- Store an exponential moving average of our speed over the past seconds
	local timeInSeconds = 1;

	local ticksPerTime = timeInSeconds / TimerMan.AIDeltaTimeSecs;
	AverageVel = AverageVel - (AverageVel / ticksPerTime);
	AverageVel = AverageVel + (SharedBehaviors.GetRealVelocity(Owner) / ticksPerTime);

	return AverageVel;
end

-- move to the next waypoint
function SharedBehaviors.GoToWpt(AI, Owner, Abort)
	-- check if we have arrived
	if not (Owner.AIMode == Actor.AIMODE_SQUAD or Owner:GetWaypointListSize() > 0) then
		if not Owner.MOMoveTarget then
			if SceneMan:ShortestDistance(Owner:GetLastAIWaypoint(), Owner.Pos, false).Largest < Owner.Height * 0.15 then
				Owner:ClearAIWaypoints();
				Owner:ClearMovePath();
				Owner:DrawWaypoints(false);
				AI:CreateSentryBehavior(Owner);

				if Owner.AIMode == Actor.AIMODE_GOTO then
					AI.SentryFacing = Owner.HFlipped; -- guard this direction
					AI.SentryPos = Vector(Owner.Pos.X, Owner.Pos.Y); -- guard this point
				end

				return true;
			end
		end
	end

	-- is Y1 lower down in the scene, compared to Y2?
	local Lower = function(Y1, Y2, margin)
		return Y1.Pos and Y2.Pos and (Y1.Pos.Y - margin > Y2.Pos.Y);
	end

	local ArrivedTimer = Timer();
	local UpdatePathTimer = Timer();

	if Owner.MOMoveTarget then
		UpdatePathTimer:SetSimTimeLimitMS(RangeRand(7000, 8000));
	else
		UpdatePathTimer:SetSimTimeLimitMS(RangeRand(12000, 14000));
	end

	local NoLOSTimer = Timer();
	NoLOSTimer:SetSimTimeLimitMS(1000);

	local StuckTimer = Timer();
	StuckTimer:SetSimTimeLimitMS(1000);
	local AverageVel = Owner.Vel;

	local nextLatMove = AI.lateralMoveState;
	local nextAimAngle = Owner:GetAimAngle(false) * 0.95;
	local flightThrust = false;
	local flightActive = false;
	local PrevWptPos = Vector(Owner.Pos.X, Owner.Pos.Y);
	local sweepCW = true;
	local sweepRange = 0;
	local digState = AHuman.NOTDIGGING;
	local obstacleState = Actor.PROCEEDING;
	local DigProgressTimer = Timer();
	DigProgressTimer:SetSimTimeLimitMS(AI_DIG_PROGRESS_TIMEOUT_MS);
	local DigCooldownTimer = Timer();
	DigCooldownTimer:SetSimTimeLimitMS(AI_DIG_RETRY_COOLDOWN_MS);
	DigCooldownTimer.ElapsedSimTimeMS = AI_DIG_RETRY_COOLDOWN_MS + 1; -- allow the first dig immediately; Reset on abort starts the real cooldown
	local TunnelTimer = Timer();
	TunnelTimer:SetSimTimeLimitMS(AI_TUNNEL_RETRY_INTERVAL_MS);
	local DigBlockedPos = nil;
	local DigBestDist = 0;
	local Obst = {R_LOW = 1, R_FRONT = 2, R_HIGH = 3, R_UP = 5, L_UP = 6, L_HIGH = 8, L_FRONT = 9, L_LOW = 10};
	local Facings = {{aim=0, facing=0}, {aim=1.4, facing=1.4}, {aim=1.4, facing=math.pi-1.4}, {aim=0, facing=math.pi}};
	local function HitsObstacleAt(angle)
		return SceneMan:CastObstacleRay(Owner.Pos, Vector(Owner.Radius * 0.75, 0):RadRotate(angle), Vector(), Vector(), Owner.ID, Owner.IgnoresWhichTeam, rte.grassID, 3) > -1;
	end
	local function FeetOnGround()
		local hasFoot = false;
		if Owner.FGFoot then
			hasFoot = true;
			local p = Owner.FGFoot.Pos + Vector(0, 4);
			if SceneMan:GetTerrMatter(p.X, p.Y) ~= rte.airID then
				return true;
			end
		end
		if Owner.BGFoot then
			hasFoot = true;
			local p = Owner.BGFoot.Pos + Vector(0, 4);
			if SceneMan:GetTerrMatter(p.X, p.Y) ~= rte.airID then
				return true;
			end
		end
		if not hasFoot then
			local p = Owner.Pos + Vector(0, Owner.Height * 0.2 + 4);
			if SceneMan:GetTerrMatter(p.X, p.Y) ~= rte.airID then
				return true;
			end
		end
		return false;
	end

	local function SideBlocked(direction)
		local length = Owner.Radius + 5;
		for _, offsetY in ipairs({-22, -14, -6, 0}) do
			local origin = Owner.Pos + Vector(0, offsetY);
			if SceneMan:CastObstacleRay(origin, Vector(length * direction, 0), Vector(), Vector(), Owner.ID, Owner.IgnoresWhichTeam, rte.grassID, 3) > -1 then
				return true;
			end
		end
		return false;
	end

	local NeedsNewPath, Waypoint, HasMovePath, Dist, CurrDist;
	NeedsNewPath = true;

	local function GetDigCapacity()
		return SharedBehaviors.GetActorDigStrength(Owner);
	end

	-- Equip the tool that can actually break the needed material: regular Diggers are chosen by their
	-- pathfinding estimate, while the Constructor's script digs up to AI_CONSTRUCTOR_DIG_STRENGTH (200)
	-- despite its tiny estimate. neededIntegrity nil means "keep the current Constructor if chosen".
	local function EquipDiggingToolFor(neededIntegrity)
		local diggerStrength = Owner.DigStrength or 0;
		if Owner:HasObjectInGroup("Tools - Constructors") then
			local heldTool = Owner.EquippedItem;
			local holdingConstructor = heldTool and heldTool:HasObjectInGroup("Tools - Constructors");
			if diggerStrength <= 35 then
				return Owner:EquipDeviceInGroup("Tools - Constructors", true);
			end
			if neededIntegrity == nil then
				if holdingConstructor then
					return true;
				end
			elseif neededIntegrity > diggerStrength and neededIntegrity <= AI_CONSTRUCTOR_DIG_STRENGTH then
				if holdingConstructor or Owner:EquipDeviceInGroup("Tools - Constructors", true) then
					return true;
				end
			end
		end
		return Owner:EquipDiggingTool(true);
	end

	-- Returns the material structural integrity at a scene position, or 0 for air/unknown.
	local function GetTerrainIntegrity(pos)
		local materialID = SceneMan:GetTerrMatter(pos.X, pos.Y);
		if materialID == rte.airID then
			return 0;
		end
		local material = SceneMan:GetMaterialFromID(materialID);
		if not material then
			return 0;
		end
		return material.StructuralIntegrity or 0;
	end

	local function StopDigging()
		digState = AHuman.NOTDIGGING;
		obstacleState = Actor.PROCEEDING;
		AI.deviceState = AHuman.STILL;
		AI.fire = false;
		DigBlockedPos = nil;
		DigProgressTimer:Reset();
		StuckTimer:SetSimTimeLimitMS(1000);
		Owner:EquipFirearm(true);
	end

	local function AbortDigging()
		StopDigging();
		DigCooldownTimer:Reset();
		-- Ask for a fresh path instead of grinding the same wall again.
		Waypoint = nil;
		NeedsNewPath = true;
		UpdatePathTimer:Reset();
		StuckTimer:Reset();
	end

	Owner:RemoveNumberValue("AI_StuckForTime");

	while true do
		Waypoint = nil;
		HasMovePath = false;
		AI.avoidBurst = false;

		-- ugh
		for pos in Owner.MovePath do
			HasMovePath = true;
			Waypoint = {};
			Waypoint.Pos = pos;
			Waypoint.Type = nil;
			if Owner.MovePathSize == 1 then
				Waypoint.Type = "last";
			end
			break;
		end

		if Waypoint ~= nil and Waypoint.Type ~= "air" then
			local Free = Vector();

			-- only if we have a digging tool
			if Waypoint.Type ~= "drop" and Owner:HasObjectInGroup("Tools - Diggers") then
				local PathSegRay = SceneMan:ShortestDistance(PrevWptPos, Waypoint.Pos, false); -- detect material blocking the path and start digging through it
				if AI.teamBlockState ~= Actor.BLOCKED and not AI.Target and SceneMan:CastStrengthRay(PrevWptPos, PathSegRay, 4, Free, 2, rte.doorID, true) then
					if SceneMan:ShortestDistance(Owner.Pos, Free, false):MagnitudeIsLessThan(Owner.Height*0.4) then	-- check that we're close enough to start digging
						local digCapacity = GetDigCapacity();
						local requiredIntegrity = GetTerrainIntegrity(Free);
						if requiredIntegrity <= digCapacity then
							if DigCooldownTimer:IsPastSimTimeLimit() then
								if digState == AHuman.NOTDIGGING then
									DigProgressTimer:Reset();
									DigBestDist = math.huge;
									DigBlockedPos = nil;
									EquipDiggingToolFor(requiredIntegrity); -- use the strongest tool that can break this wall
								end
								digState = AHuman.STARTDIG;
								AI.deviceState = AHuman.DIGGING;
								obstacleState = Actor.DIGPAUSING;
								AI.jump = false;
								nextLatMove = Actor.LAT_STILL;
								sweepRange = math.min(AI_DIG_SWEEP_RANGE, Owner.AimRange);
								StuckTimer:SetSimTimeLimitMS(6000);
							else
								digState = AHuman.NOTDIGGING;
								obstacleState = Actor.PROCEEDING;
							end
						else
							-- Material is too hard for anything we carry: do not waste ammo grinding it, request another route.
							if digState ~= AHuman.NOTDIGGING then
								StopDigging();
							else
								digState = AHuman.NOTDIGGING;
								obstacleState = Actor.PROCEEDING;
							end
							if DigCooldownTimer:IsPastSimTimeLimit() then
								DigCooldownTimer:Reset();
								Waypoint = nil;
								NeedsNewPath = true;
								UpdatePathTimer:Reset();
								StuckTimer:Reset();
							end
						end
					else
						if digState ~= AHuman.NOTDIGGING then
							StopDigging();
						else
							digState = AHuman.NOTDIGGING;
							obstacleState = Actor.PROCEEDING;
						end
					end
				else
					if digState ~= AHuman.NOTDIGGING then
						StopDigging();
					else
						digState = AHuman.NOTDIGGING;
						obstacleState = Actor.PROCEEDING;
						StuckTimer:SetSimTimeLimitMS(1000);
					end
				end
			elseif digState ~= AHuman.NOTDIGGING then
				StopDigging();
			end

			if Waypoint and digState == AHuman.NOTDIGGING and AI.deviceState ~= AHuman.DIGGING then
				-- if our path isn't blocked enough to dig, but the headroom is too little, start crawling to get through
				local heading = SceneMan:ShortestDistance(Owner.Pos, Waypoint.Pos, false):SetMagnitude(Owner.Height*0.5);

				-- This gets the angle of the heading vector relative to flat (i.e, straight along the X axis)
				-- This gives a range of [0, 90]
				-- 0 is pointing straight left/right, and 90 is pointing straight up/down.
				local angleRadians = math.abs(math.atan2(-(heading.X * heading.Y), heading.X * heading.X));
				local angleDegrees = angleRadians * (180 / math.pi);

				-- We only crawl it it's quite flat, otherwise climb
				local crawlThresholdDegrees = 30;
				if angleDegrees <= crawlThresholdDegrees and Owner.Head and Owner.Head:IsAttached() then
					local topHeadPos = Owner.Head.Pos - Vector(0, Owner.Head.Radius*0.7);

					-- first check up to the top of the head, and then from there forward
					if SceneMan:CastStrengthRay(Owner.Pos, topHeadPos - Owner.Pos, 5, Free, 4, rte.doorID, true) or SceneMan:CastStrengthRay(topHeadPos, heading, 5, Free, 4, rte.doorID, true) then
						AI.proneState = AHuman.PRONE;
					else
						AI.proneState = AHuman.NOTPRONE;
					end
				else
					AI.proneState = AHuman.NOTPRONE;
				end
			end
		end

		if (Waypoint == nil or Waypoint.Type == "air") and digState ~= AHuman.NOTDIGGING then
			StopDigging();
		end

		if Waypoint == nil or not Waypoint.Type then
			ArrivedTimer:SetSimTimeLimitMS(0);
		elseif Waypoint.Type == "last" then
			ArrivedTimer:SetSimTimeLimitMS(300);
		else	-- air or corner wpt
			ArrivedTimer:SetSimTimeLimitMS(0);
		end

		AverageVel = SharedBehaviors.UpdateAverageVel(Owner, AverageVel);

		local stuckThreshold = 2.5; -- pixels per second of movement we need to be considered not stuck

		-- Cap AverageVel, so if we have a spike in velocity it doesn't take too long to come back down
		AverageVel:CapMagnitude(stuckThreshold * 5)

		-- Reset our stuck timer if we're moving
		if AverageVel:MagnitudeIsGreaterThan(stuckThreshold) then
			if StuckTimer:IsPastSimTimeLimit() then
				Owner:RemoveNumberValue("AI_StuckForTime");
			end
			StuckTimer:Reset();
		end

		if AI.refuel and Owner.Jetpack then
			-- if jetpack is full or we are falling we can stop refuelling
			if Owner.Jetpack.JetTimeLeft > Owner.Jetpack.JetTimeTotal * 0.98 or (AI.flying and Owner.Vel.Y < -3 and Owner.Jetpack.JetTimeLeft > AI.minBurstTime*2) then
				AI.refuel = false;
			elseif not AI.flying then
				AI.jump = false;
				AI.lateralMoveState = Actor.LAT_STILL;
			end
		elseif UpdatePathTimer:IsPastSimTimeLimit() then
			UpdatePathTimer:Reset();

			AI.deviceState = AHuman.STILL;
			AI.proneState = AHuman.NOTPRONE;
			AI.jump = false;
			nextLatMove = Actor.LAT_STILL;
			digState = AHuman.NOTDIGGING;
			Waypoint = nil;
			NeedsNewPath = true; -- update the path
		elseif StuckTimer:IsPastSimTimeLimit() then	-- dislodge
			-- If a non-final waypoint is within the normal shelf but its exact height cannot be reached (small step,
			-- ladder well or floor-snap mismatch), accept it once we are already stuck instead of orbiting forever.
			if Waypoint and Waypoint.Type ~= "last" and SceneMan:ShortestDistance(Owner.Pos, Waypoint.Pos, false):MagnitudeIsLessThan(Owner.MoveProximityLimit) then
				PrevWptPos = Waypoint.Pos;
				Owner:RemoveMovePathBeginning();
				UpdatePathTimer:Reset();
				Waypoint = nil;
				StuckTimer:Reset();
				AI.jump = false;
				nextLatMove = Actor.LAT_STILL;
			end
			Owner:SetNumberValue("AI_StuckForTime", StuckTimer.ElapsedSimTimeMS);
			if AI.jump then
				if Owner.Jetpack and Owner.Jetpack.JetTimeLeft < AI.minBurstTime then	-- out of fuel
					AI.jump = false;
					AI.refuel = true;
					nextLatMove = Actor.LAT_STILL;
				else
					local chance = PosRand();
					if chance < 0.1 then
						nextLatMove = Actor.LAT_LEFT;
					elseif chance > 0.9 then
						nextLatMove = Actor.LAT_RIGHT;
					else
						nextLatMove = Actor.LAT_STILL;
					end
				end
			else
				local updateInterval = SettingsMan.AIUpdateInterval;

				-- Try swapping direction, with a 15% random chance per tick while we're stuck
				if PosRand() > (1 - 0.15) / updateInterval then
					nextLatMove = AI.lateralMoveState == Actor.LAT_LEFT and Actor.LAT_RIGHT or Actor.LAT_LEFT;
				end

				-- Try swapping prone/unprone, with a 0.5% random chance per tick while we're stuck
				if PosRand() > (1 - 0.005) / updateInterval then
					AI.proneState = AI.proneState == AHuman.PRONE and AHuman.NOTPRONE or AHuman.PRONE;
				end

				-- refuelling done
				if AI.refuel and Owner.Jetpack and Owner.Jetpack.JetpackType == AEJetpack.Standard and Owner.Jetpack.JetTimeLeft >= Owner.Jetpack.JetTimeTotal * 0.99 then
					AI.jump = true;
				end
			end
		elseif not NeedsNewPath then	-- we have a list of waypoints, follow it
			if Owner.MovePathSize == 0 then	-- arrived
				if Owner.MOMoveTarget then -- following actor
					if Owner.MOMoveTarget:IsActor() then
						local Trace = SceneMan:ShortestDistance(Owner.Pos, Owner.MOMoveTarget.Pos, false);
						if Trace.Largest < Owner.Height * 0.5 + (Owner.MOMoveTarget.Height or 100) * 0.5 and
							SceneMan:CastStrengthRay(Owner.Pos, Trace, 5, Vector(), 4, rte.grassID, true)
						then -- add a waypoint if the MOMoveTarget is close and in LOS
							Waypoint = {Pos=SceneMan:MovePointToGround(Owner.MOMoveTarget.Pos, Owner.Height*0.2, 4)};
						else
							NeedsNewPath = true; -- update the path
						end
					end
				else	-- moving towards a scene point
					--local GroundPos = Owner:GetLastAIWaypoint()
					local GroundPos = SceneMan:MovePointToGround(Owner:GetLastAIWaypoint(), Owner.Height*0.2, 4);
					if SceneMan:ShortestDistance(GroundPos, Owner.Pos, false).Largest < Owner.Height * 0.4 then
						if Owner.AIMode == Actor.AIMODE_GOTO then
							AI.SentryFacing = Owner.HFlipped; -- guard this direction
							AI.SentryPos = Vector(Owner.Pos.X, Owner.Pos.Y); -- guard this point
							AI:CreateSentryBehavior(Owner);
						end

						Owner:ClearAIWaypoints();
						Owner:ClearMovePath();
						Owner:DrawWaypoints(false);
						return true;
					else
						-- We have no waypoints left but are not at the target either; ask for a new path next frame instead of idling.
						NeedsNewPath = true;
					end
				end
			else
				if Waypoint then
					if Owner.MOMoveTarget and MovableMan:ValidMO(Owner.MOMoveTarget) then
						local Trace = SceneMan:ShortestDistance(Owner.Pos, Owner.MOMoveTarget.Pos, false);

						-- WTF is the following code for? It causes us to idle and do nothing forever??
						if Owner.MOMoveTarget.Team == Owner.Team then
							if Trace.Largest > Owner.Height * 0.3 + (Owner.MOMoveTarget.Height or 100) * 0.3 then
								Waypoint.Pos = Owner.MOMoveTarget.Pos;
							else	-- arrived
								if not AI.flying then
									while true do
										StuckTimer:Reset();
										UpdatePathTimer:Reset();
										AI.lateralMoveState = Actor.LAT_STILL;
										AI.jump = false;

										local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
										if _abrt then return true end

										if Owner.MOMoveTarget and MovableMan:ValidMO(Owner.MOMoveTarget) then
											Trace = SceneMan:ShortestDistance(Owner.Pos, Owner.MOMoveTarget.Pos, false);
											if Trace.Largest > Owner.Height * 0.4 + (Owner.MOMoveTarget.Height or 100) * 0.4 or
												SceneMan:CastStrengthRay(Owner.Pos, Trace, 5, Vector(), 4, rte.doorID, true)
											then
												Waypoint = nil;
												NeedsNewPath = true; -- update the path
												break;
											end
										else -- MOMoveTarget gone
											return true;
										end
									end
								end
							end
						elseif Trace.Largest < Owner.Height * 0.33 + (Owner.MOMoveTarget.Height or 100) * 0.33 then -- enemy MO
							Waypoint.Pos = Owner.MOMoveTarget.Pos;
						end
					end

					if Waypoint then
						CurrDist = SceneMan:ShortestDistance(Owner.Pos, Waypoint.Pos, false);

						-- digging
						if digState ~= AHuman.NOTDIGGING then
							-- Never use the jetpack while digging: it destabilizes aim and wastes fuel.
							AI.jump = false;
							nextLatMove = Actor.LAT_STILL;
							-- Combat takes priority over tunneling: drop the dig and rearm.
							if AI.Target and MovableMan:ValidMO(AI.Target) then
								StopDigging();
								DigCooldownTimer:Reset();
							elseif not EquipDiggingToolFor(nil) then	-- switch to the digger if we have one
								StopDigging();
								DigCooldownTimer:Reset();
							else
								local equippedTool = Owner.EquippedItem;
								local isConstructor = equippedTool and equippedTool:HasObjectInGroup("Tools - Constructors");
								local digCapacity = GetDigCapacity();
								local toWaypoint = SceneMan:ShortestDistance(Owner.Pos, Waypoint.Pos, false);
								if toWaypoint.Magnitude <= Owner.MoveProximityLimit * 0.75 then
									-- Reached the dig target; switch back to a firearm.
									StopDigging();
								elseif Owner.FirearmIsEmpty and not isConstructor then	-- reload if the digger is empty
									AI.fire = false;
									AI.Ctrl:SetState(Controller.WEAPON_RELOAD, true);
									if DigProgressTimer:IsPastSimTimeLimit() then
										AbortDigging();
									end
								elseif AI.teamBlockState == Actor.BLOCKED then
									AI.fire = false;
									nextLatMove = Actor.LAT_STILL;
								else
									local centerAngle = toWaypoint.AbsRadAngle;
									local FreeCheck = Vector();

									-- Body-height clearance straight ahead: center plus two points above it.
									local canAdvance = true;
									for _, verticalOffset in ipairs({0, -8, -16}) do
										if SceneMan:CastNotMaterialRay(Owner.Pos + Vector(0, verticalOffset), Vector(14, 0):RadRotate(centerAngle), rte.airID, 3, false) >= 0 then
											canAdvance = false;
											break;
										end
									end
									if canAdvance then
										if toWaypoint.X < -1 then
											nextLatMove = Actor.LAT_LEFT;
										elseif toWaypoint.X > 1 then
											nextLatMove = Actor.LAT_RIGHT;
										end
									else
										nextLatMove = Actor.LAT_STILL;
									end

									-- Fire only at material still blocking the body-height passage we need.
									-- Check the hit material so we abort on walls harder than our digger instead of grinding them.
									local hasObstacle = false;
									local undiggableObstacle = false;
									local obstaclePos = nil;
									local maxObstacleIntegrity = 0;
									for _, verticalOffset in ipairs({0, -8, -16, -24, 8}) do
										if SceneMan:CastStrengthRay(Owner.Pos + Vector(0, verticalOffset), Vector(64, 0):RadRotate(centerAngle), 4, FreeCheck, 2, rte.doorID, true) then
											local materialID = SceneMan:GetTerrMatter(FreeCheck.X, FreeCheck.Y);
											if materialID ~= rte.airID then
												local material = SceneMan:GetMaterialFromID(materialID);
												local integrity = material and (material.StructuralIntegrity or 0) or 0;
												if integrity > maxObstacleIntegrity then
													maxObstacleIntegrity = integrity;
												end
												if integrity > digCapacity then
													undiggableObstacle = true;
													break;
												end
											end
											hasObstacle = true;
											if not obstaclePos then
												obstaclePos = Vector(FreeCheck.X, FreeCheck.Y);
											end
										end
									end

									if undiggableObstacle then
										AbortDigging();
									elseif hasObstacle and obstaclePos then
										-- Switch to the Constructor when the blocking material is harder than our digger can break.
										if maxObstacleIntegrity > (Owner.DigStrength or 0) then
											EquipDiggingToolFor(maxObstacleIntegrity);
										end
										obstacleState = Actor.PROCEEDING;
										-- Aim at the nearest blocking point instead of the far waypoint direction, so the
										-- tunnel follows the shortest line through the wall and does not waste ammo into air.
										local digAngle = SceneMan:ShortestDistance(Owner.Pos, obstaclePos, false).AbsRadAngle;
										local aimAngle = Owner:GetAimAngle(true);
										local aimVec = Vector(1, 0):RadRotate(aimAngle);
										local digVec = Vector(1, 0):RadRotate(digAngle);
										local aimFacingDig = (aimVec.X * digVec.X + aimVec.Y * digVec.Y) > 0;
										AI.fire = aimFacingDig and math.abs(math.asin(aimVec:Cross(digVec))) < sweepRange;
										local DigTarget = Vector(1, 0):RadRotate(digAngle + (sweepCW and sweepRange or -sweepRange));
										local aimFacingSweep = (aimVec.X * DigTarget.X + aimVec.Y * DigTarget.Y) > 0.7;
										if aimFacingSweep and math.abs(math.asin(aimVec:Cross(DigTarget))) < 0.1 then
											AI.Ctrl.AnalogAim = DigTarget;
											sweepCW = not sweepCW;
										else
											local sweepSpeed = 10.0;
											local sweepDir = sweepCW and 1 or -1;
											AI.Ctrl.AnalogAim = Vector(1, 0):RadRotate(aimAngle + sweepDir * TimerMan.AIDeltaTimeSecs * sweepSpeed);
										end

										-- Progress check: stop digging when neither the actor nor the blocking material moves.
										if not DigBlockedPos then
											DigBlockedPos = obstaclePos;
											DigBestDist = toWaypoint.Magnitude;
											DigProgressTimer:Reset();
										else
											if SceneMan:ShortestDistance(DigBlockedPos, obstaclePos, SceneMan.SceneWrapsX).Magnitude > 6 then
												DigBlockedPos = obstaclePos;
												DigProgressTimer:Reset();
											end
											if toWaypoint.Magnitude < DigBestDist - 4 then
												DigBestDist = toWaypoint.Magnitude;
												DigProgressTimer:Reset();
											end
											if DigProgressTimer:IsPastSimTimeLimit() then
												AbortDigging();
											end
										end
									else
										obstacleState = Actor.PROCEEDING;
										AI.Ctrl.AnalogAim = Vector(1, 0):RadRotate(centerAngle);
										AI.fire = false;
										DigBlockedPos = nil;
										DigProgressTimer:Reset();
									end
								end
							end
						else	-- not digging
							if not AI.Target then
								AI.fire = false;
							end

							local grounded = FeetOnGround();

							-- While airborne require a tighter arrival so the actor actually reaches the corner waypoint
							-- before switching to the next ledge instead of cutting the corner and dropping down the shaft.
							local tolerance = Owner.MoveProximityLimit;
							if not grounded then
								tolerance = math.max(10.0, Owner.MoveProximityLimit * 0.6);
							elseif AI.jump or Owner.Vel.Y < -0.5 then
								tolerance = math.max(8.0, Owner.MoveProximityLimit * 0.5);
							end

							if CurrDist:MagnitudeIsGreaterThan(tolerance) then	-- not close enough to the waypoint
								ArrivedTimer:Reset();

								-- check if we have LOS to the waypoint
								if SceneMan:CastObstacleRay(Owner.Pos, CurrDist, Vector(), Vector(), Owner.ID, Owner.IgnoresWhichTeam, rte.grassID, 9) < 0 then
									NoLOSTimer:Reset();
								elseif NoLOSTimer:IsPastSimTimeLimit() then	-- calculate new path
									Waypoint = nil;
									NeedsNewPath = true; -- update the path
									nextLatMove = Actor.LAT_STILL;

									if Owner.AIMode == Actor.AIMODE_GOLDDIG and digState == AHuman.NOTDIGGING and math.random() < 0.5 then
										return true; -- end this behavior and look for gold again
									end
								end
							elseif ArrivedTimer:IsPastSimTimeLimit() then	-- only remove a waypoint if we have been close to it for a while
								if Waypoint.Type == "last" then
									if not AI.flying and Owner.Vel.Largest < 5 then
										if not Owner.MOMoveTarget then
											local ProxyWpt = SceneMan:MovePointToGround(Owner:GetLastAIWaypoint(), Owner.Height*0.2, 4);
											if SceneMan:ShortestDistance(Owner.Pos, ProxyWpt, false).Largest < Owner.Height*0.4 then
												Owner:ClearAIWaypoints();
												Owner:ClearMovePath();
												Owner:DrawWaypoints(false);
												break;
											end
										end

										PrevWptPos = Waypoint.Pos;
										Owner:RemoveMovePathBeginning();
										UpdatePathTimer:Reset();
										Waypoint = nil;
										NeedsNewPath = true; -- update the path
									end
								else
									PrevWptPos = Waypoint.Pos;
									Owner:RemoveMovePathBeginning();
									UpdatePathTimer:Reset();
									Waypoint = nil;
								end
							end

							if Waypoint then	-- move towards the waypoint
								local dx = CurrDist.X;
								local dy = Waypoint.Pos.Y - Owner.Pos.Y;
								local waypointAbove = dy < -12;

								-- Horizontal steering. On foot press toward the waypoint directly; in the air use velocity
								-- damping with a wide dead band so the actor does not flip-flop left/right every frame.
								local forcedLateral = false;
								if Waypoint.Type == "right" then
									if dx > -3 then
										nextLatMove = Actor.LAT_RIGHT;
										forcedLateral = true;
									end
								elseif Waypoint.Type == "left" then
									if dx < 3 then
										nextLatMove = Actor.LAT_LEFT;
										forcedLateral = true;
									end
								end

								-- Do not take off for a shaft/ledge until we are lined up underneath the waypoint and
								-- have braked any running momentum; otherwise the actor slams into the shaft wall while
								-- still holding full ground speed and burns its whole fuel tank.
								local aligningTakeoff = grounded and waypointAbove and (math.abs(dx) > 4 or math.abs(Owner.Vel.X) > 1.5);
								if not forcedLateral then
									if aligningTakeoff then
										if dx < -4 then
											nextLatMove = Actor.LAT_LEFT;
										elseif dx > 4 then
											nextLatMove = Actor.LAT_RIGHT;
										else
											nextLatMove = Actor.LAT_STILL;
										end
									elseif grounded and not waypointAbove and not flightActive then
										if dx < -3 then
											nextLatMove = Actor.LAT_LEFT;
										elseif dx > 3 then
											nextLatMove = Actor.LAT_RIGHT;
										else
											nextLatMove = Actor.LAT_STILL;
										end
									else
										-- Gentle lateral speed with braking: high-speed corrections swung the actor into
										-- narrow shaft walls, killing upward momentum and burning all the jetpack fuel.
										-- While climbing a shaft keep lateral corrections small and centered; for level
										-- traversal/landing move faster so the actor does not hover (and burn fuel) for seconds.
										local lateralGain = waypointAbove and 0.06 or 0.12;
										local lateralMax = waypointAbove and 0.8 or 1.8;
										local desiredVelocityX = math.max(-lateralMax, math.min(lateralMax, dx * lateralGain));
										local lateralDeadband = waypointAbove and 6 or 2.5;
										if math.abs(dx) < lateralDeadband then
											desiredVelocityX = 0;
										end
										if Owner.Vel.X < desiredVelocityX - 0.5 then
											nextLatMove = Actor.LAT_RIGHT;
										elseif Owner.Vel.X > desiredVelocityX + 0.5 then
											nextLatMove = Actor.LAT_LEFT;
										else
											nextLatMove = Actor.LAT_STILL;
										end
									end
								end

								-- While flying vertically next to a ledge or wall, nudge away from the obstacle on one
								-- side. Otherwise the jetpack can keep pressing the actor into a roof edge/corner, killing
								-- all upward progress while still draining the whole fuel tank.
								if not grounded and flightActive and waypointAbove and math.abs(dx) <= 12 then
									local blockedLeft = SideBlocked(-1);
									local blockedRight = SideBlocked(1);
									if blockedLeft and not blockedRight then
										nextLatMove = Actor.LAT_RIGHT;
									elseif blockedRight and not blockedLeft then
										nextLatMove = Actor.LAT_LEFT;
									end
								end

								-- While airborne always face the direction we are about to thrust. Pressing a lateral
								-- direction while facing the other way strafes backwards via the jetpack tilt and makes
								-- the actor visibly spin/turn its back in the shaft.
								if not grounded and not AI.Target then
									if nextLatMove == Actor.LAT_RIGHT and Owner.HFlipped then
										Owner.HFlipped = false;
									elseif nextLatMove == Actor.LAT_LEFT and not Owner.HFlipped then
										Owner.HFlipped = true;
									end
								end

								local obstacleJump = false;
								if grounded and not waypointAbove and Waypoint.Type ~= "drop" and not Lower(Waypoint, Owner, 20) and Owner.Jetpack and Owner.Jetpack.JetpackType == AEJetpack.Standard then
									-- hop over genuinely low obstacles straight ahead only
									if nextLatMove == Actor.LAT_RIGHT and HitsObstacleAt(0) and not HitsObstacleAt(0.55) and not HitsObstacleAt(1.25) then
										obstacleJump = true;
									elseif nextLatMove == Actor.LAT_LEFT and HitsObstacleAt(math.pi) and not HitsObstacleAt(math.pi - 0.55) and not HitsObstacleAt(math.pi - 1.25) then
										obstacleJump = true;
									end
								end

								if Owner.Jetpack then
									if Owner.Jetpack.JetTimeLeft < AI.minBurstTime and (not AI.flying or Owner.Vel.Y > 4) then
										AI.jump = false; -- not enough fuel left, no point in jumping yet
										AI.refuel = true;
										flightThrust = false;
									else
										if waypointAbove then
											flightActive = true;
										elseif grounded then
											flightActive = false;
										end

										-- While airborne after a climb, keep controlling vertical speed near a ledge-level
										-- waypoint so the actor can step sideways onto the floor instead of dropping down.
										local landingAssist = not grounded and flightActive and dy > -12 and dy < 48;
										local wantThrust = false;

										if aligningTakeoff then
											wantThrust = false;
											flightThrust = false;
										elseif obstacleJump then
											-- Short hop onto a low obstacle: let the burst trigger normally.
											wantThrust = true;
											flightThrust = false;
										elseif waypointAbove or landingAssist then
											local desiredVy;
											if dy < 0 then
												-- Approach upward: fast when far below, slow when close to the point.
												desiredVy = math.max(-6.5, math.min(-0.5, dy * 0.10));
											elseif landingAssist then
												-- Hold altitude while translating sideways onto the ledge; settle down only near the point.
												if math.abs(dx) > 8 then
													desiredVy = math.max(-0.3, math.min(0.3, dy * 0.03));
												else
													desiredVy = math.min(2.5, dy * 0.18);
												end
											else
												desiredVy = 0;
											end

											-- Hysteresis bang-bang keeps vertical speed near the desired value. Cutting the
											-- jetpack off completely at the top of a shaft made actors fall back down and retry.
											local low = desiredVy - 0.35;
											local high = desiredVy + 0.35;
											if flightThrust then
												if Owner.Vel.Y <= low then
													flightThrust = false;
												end
											else
												if Owner.Vel.Y >= high then
													flightThrust = true;
												end
											end

											wantThrust = flightThrust;
											if wantThrust then
												AI.avoidBurst = true;
											end
										else
											flightThrust = false;
										end

										AI.jump = wantThrust;
									end
								else
									flightThrust = false;
									flightActive = false;
									AI.jump = false;
								end
							end
						end
					end
				end
			end
		else	-- no waypoint list
			NeedsNewPath = false;

			local Trace = SceneMan:ShortestDistance(Owner.Pos, Owner:GetLastAIWaypoint(), false);
			Owner:UpdateMovePath();

			-- wait until movepath is updated
			while Owner.IsWaitingOnNewMovePath do
				local _ai, _ownr, _abrt = coroutine.yield();
				if _abrt then return true end
			end

			-- No path found, but the objective may be behind terrain we can tunnel through. Add a short
			-- temporary tunnel waypoint just past the first diggable obstacle and let the digging logic work.
			if Owner.MovePathSize == 0 and not Owner.MOMoveTarget and Owner:GetWaypointListSize() > 0 and Owner:HasObjectInGroup("Tools - Diggers") and not AI.Target and TunnelTimer:IsPastSimTimeLimit() then
				TunnelTimer:Reset();
				local GoalPos = Owner:GetLastAIWaypoint();
				local GoalVec = SceneMan:ShortestDistance(Owner.Pos, GoalPos, false);
				if GoalVec.Magnitude > Owner.Height * 0.5 then
					local CastOrigin = Owner.Pos + Vector(0, -Owner.Height * 0.15);
					local CastRay = SceneMan:ShortestDistance(CastOrigin, GoalPos, false);
					CastRay:CapMagnitude(AI_TUNNEL_RAY_LENGTH);
					local Hit = Vector();
					if SceneMan:CastStrengthRay(CastOrigin, CastRay, 4, Hit, 2, rte.doorID, true) then
						local hitIntegrity = GetTerrainIntegrity(Hit);
						if hitIntegrity > 0 and hitIntegrity <= GetDigCapacity() then
							local tunnelPoint = Hit + CastRay.Normalized * AI_TUNNEL_STEP;
							SceneMan:ForceBounds(tunnelPoint);
							if SceneMan:ShortestDistance(Owner.Pos, tunnelPoint, false):MagnitudeIsGreaterThan(Owner.Height * 0.3) then
								Owner:AddToMovePathEnd(tunnelPoint);
							end
						end
					end
				end
			end

			-- have we arrived?
			if not Owner.MOMoveTarget then
				local ProxyWpt = SceneMan:MovePointToGround(Owner:GetLastAIWaypoint(), Owner.Height*0.2, 5);
				local Trace = SceneMan:ShortestDistance(Owner.Pos, ProxyWpt, false);
				if Trace.Largest < Owner.Height*0.25 and not SceneMan:CastStrengthRay(Owner.Pos, Trace, 6, Vector(), 3, rte.grassID, true) then
					if Owner.AIMode == Actor.AIMODE_GOTO then
						AI.SentryPos = Vector(Owner.Pos.X, Owner.Pos.Y);
						AI:CreateSentryBehavior(Owner);
					end

					Owner:ClearAIWaypoints();
					Owner:ClearMovePath();
					Owner:DrawWaypoints(false);

					break;
				end
			end

			Owner:DrawWaypoints(true);
			NoLOSTimer:Reset();
		end

		-- movement commands
		if (AI.Target and AI.BehaviorName ~= "AttackTarget" and not AI.PickupHD) or (Owner.AIMode ~= Actor.AIMODE_SQUAD and (AI.BehaviorName == "ShootArea" or AI.BehaviorName == "FaceAlarm")) then
			if Owner.aggressive then	-- the aggressive behavior setting makes the AI pursue waypoint at all times
				AI.lateralMoveState = nextLatMove;
			else
				AI.lateralMoveState = Actor.LAT_STILL;
			end
			if not AI.flying then
				AI.jump = false;
			end
		else
			AI.lateralMoveState = nextLatMove;
			if digState == AHuman.NOTDIGGING then
				Owner:SetAimAngle(nextAimAngle);
				nextAimAngle = Owner:GetAimAngle(false) * 0.95; -- look straight ahead
			end
		end

		local _ai, _ownr, _abrt = coroutine.yield(); -- wait until next frame
		if _abrt then return true end
	end

	Owner:RemoveNumberValue("AI_StuckForTime");
	return true;
end

function SharedBehaviors.CalculateThreatLevel(MO, Owner)
	-- prioritize closer targets, measured in screen widths
	local dist = SceneMan:ShortestDistance(Owner.Pos, MO.Pos, false).Largest;
	local priority = -dist / FrameMan.PlayerScreenWidth;

	-- prioritize the weaker humans over crabs
	if MO.ClassName == "AHuman" then
		if MO.FirearmIsReady then	-- prioritize armed targets
			priority = priority + 1.0;
		else
			priority = priority + 0.5;
		end
	elseif MO.ClassName == "ACrab" then
		if MO.FirearmIsReady then	-- prioritize armed targets
			priority = priority + 0.7;
		else
			priority = priority + 0.3;
		end
	elseif MO.ClassName == "ADoor" then
		priority = priority * 0.3;
	end

	-- a target that can already reach us is more dangerous than one that has to close in first
	if IsActor(MO) and MO.FirearmIsReady then
		local reach = MO.AimDistance or 0;
		if reach > 0 then
			priority = priority + math.max(0.0, 1.0 - dist / (reach + 100.0)) * 0.75;
		end

		-- an armed target that is actively shooting deserves attention
		local controller = MO:GetController();
		if controller and controller:IsState(Controller.WEAPON_FIRE) then
			priority = priority + 0.35;
		end
	end

	-- enemy brains are high-value elimination/capture targets
	if IsActor(MO) and MO:HasObjectInGroup("Brains") then
		priority = priority + 0.8;
	end

	return priority - MO.Health / 500; -- prioritize damaged targets
end

-- returns true when no teammate is in the line of fire between start and endPos
function SharedBehaviors.IsLineOfFireClear(Owner, start, endPos)
	if Owner.Team < Activity.TEAM_1 then
		return true; -- no team to protect
	end

	local hitMOID = SceneMan:CastMORay(start, SceneMan:ShortestDistance(start, endPos, false), {Owner.ID}, Activity.NOTEAM, rte.grassID, true, 2);
	if hitMOID ~= rte.NoMOID then
		-- only block on a teammate body, not on projectiles or other debris of our own team
		local hitRootMO = MovableMan:GetMOFromID(MovableMan:GetRootMOID(hitMOID));
		if hitRootMO and IsActor(hitRootMO) and hitRootMO.Team == Owner.Team and hitRootMO.ID ~= Owner.RootID then
			return false;
		end
	end
	return true;
end

-- returns true when no teammate would be caught in an explosion of the given radius at pos
function SharedBehaviors.IsBlastAreaClear(Owner, pos, radius)
	if Owner.Team < Activity.TEAM_1 then
		return true; -- no team to protect
	end

	for MO in MovableMan:GetMOsInRadius(pos, radius, Activity.NOTEAM, true) do
		if IsActor(MO) and MO.Team == Owner.Team and MO.ID ~= Owner.RootID then
			return false;
		end
	end
	return true;
end

-- get the projectile properties from the magazine
function SharedBehaviors.GetProjectileData(Owner)
	local PrjDat = {MagazineName = ""};
	local Weapon, Round, Projectile;
	if Owner.EquippedItem and IsHDFirearm(Owner.EquippedItem) then
		Weapon = ToHDFirearm(Owner.EquippedItem);
		if Weapon.Magazine then
			PrjDat.MagazineName = Weapon.Magazine.PresetName;
			Round = Weapon.Magazine.NextRound;
			if Round then
				Projectile = Round.NextParticle;
			end
		end
	end
	if Round == nil or Round.IsEmpty then	-- set default values if there is no particle
		PrjDat.g = 0;
		PrjDat.vel = 100;
		PrjDat.rng = math.huge;
		PrjDat.pen = math.huge;
		PrjDat.blast = 0;
	else
		-- find muzzle velocity
		PrjDat.vel = Weapon:GetAIFireVel();
		-- half of the theoretical upper limit for the total amount of material strength this weapon can destroy in 250ms

		PrjDat.g = SceneMan.GlobalAcc.Y * 0.67 * Weapon:GetBulletAccScalar(); -- underestimate gravity
		PrjDat.vsq = PrjDat.vel^2; -- muzzle velocity squared
		PrjDat.vqu = PrjDat.vsq^2; -- muzzle velocity quad
		PrjDat.drg = 1 - Projectile.AirResistance * TimerMan.DeltaTimeSecs; -- AirResistance is stored as the ini-value times 60
		PrjDat.thr = math.min(Projectile.AirThreshold, PrjDat.vel);
		PrjDat.pen = Weapon:GetAIPenetration() * PrjDat.drg;

		PrjDat.blast = Weapon:GetAIBlastRadius();
		if PrjDat.blast > 0 or Weapon:IsInGroup("Weapons - Explosive") then
			PrjDat.exp = true; -- set this for legacy reasons
			PrjDat.pen = PrjDat.pen + 100;
		end

		-- estimate theoretical max range with ...
		local lifeTime = Weapon:GetAIBulletLifeTime();
		if lifeTime < 1 then	-- infinite life time
			PrjDat.rng = math.huge;
		elseif PrjDat.drg < 1 then	-- AirResistance
			PrjDat.rng = 0;
			local threshold = PrjDat.thr * rte.PxTravelledPerFrame; -- AirThreshold in pixels/frame
			local vel = PrjDat.vel * rte.PxTravelledPerFrame; -- muzzle velocity in pixels/frame

			for _ = 0, math.ceil(lifeTime/TimerMan.DeltaTimeMS) do
				PrjDat.rng = PrjDat.rng + vel;
				if vel > threshold then
					vel = vel * PrjDat.drg;
				end
			end
		else	-- no AirResistance
			PrjDat.rng = PrjDat.vel * rte.PxTravelledPerFrame * (lifeTime / TimerMan.DeltaTimeMS);
		end

		-- Artificially decrease reported range to make sure AI
		-- is close enough to reach target with current weapon
		-- even if it the range is calculated incorrectly
		PrjDat.rng = PrjDat.rng * 0.9;
	end

	return PrjDat;
end

-- stop the user from inadvertently modifying the storage table
local Proxy = {};
local Mt = {
	__index = SharedBehaviors,
	__newindex = function(Table, k, v)
		error("The SharedBehaviors table is read-only.", 2);
	end
}
setmetatable(Proxy, Mt);
SharedBehaviors = Proxy;