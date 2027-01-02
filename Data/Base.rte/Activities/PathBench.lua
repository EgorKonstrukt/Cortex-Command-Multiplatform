-- Headless pathfinding and actor movement benchmark activity.
--
-- Spawns a Green Dummy on one of three routes in the Path Bench Arena scene and
-- orders it to walk to a ground-snapped goal using the native AI GOTO mode.
-- The selected route comes from CCCP_PATHBENCH_ROUTE (long, floors, breach) and
-- the tick budget from CCCP_PATHBENCH_MAX_TICKS (default 7200). At the end it
-- prints one PATHBENCH_RESULT line for Tools/pathbench.py and ends the activity.

local ROUTES = {
	long = {
		startX = 200,
		goalX = 1740,
		snapStartY = 0,
		snapGoalY = 0,
		digger = false,
	},
	floors = {
		startX = 150,
		goalX = 1760,
		snapStartY = 560,
		snapGoalY = 560,
		digger = false,
	},
	breach = {
		startX = 980,
		goalX = 1180,
		snapStartY = 320,
		snapGoalY = 320,
		digger = true,
	},
};

function PathBench:StartActivity(isNewGame)
	self.finished = false;
	self.ticks = 0;
	self.waitTicks = 0;
	self.pathNodes = -1;
	self.pathDiagnosticDone = false;
	self.lastActorX = 0;
	self.lastActorY = 0;
	self.lastDist = 0;
	self.startPos = Vector(0, 0);
	self.goal = Vector(0, 0);
	self.actor = nil;

	local routeName = os.getenv("CCCP_PATHBENCH_ROUTE");
	if not routeName or routeName == "" then
		routeName = "long";
	end
	local routeConfig = ROUTES[routeName];
	if not routeConfig then
		routeName = "long";
		routeConfig = ROUTES[routeName];
	end
	self.route = routeName;

	local maxTicks = tonumber(os.getenv("CCCP_PATHBENCH_MAX_TICKS") or "");
	if not maxTicks or maxTicks < 1 then
		maxTicks = 7200;
	end
	self.maxTicks = math.floor(maxTicks);

	-- Keep human players out of the way; the benchmark actor belongs to the CPU team and is AI controlled.
	for player = Activity.PLAYER_1, Activity.MAXPLAYERCOUNT - 1 do
		if self:PlayerActive(player) and self:PlayerHuman(player) then
			self:SetViewState(Activity.OBSERVE, player);
		end
	end

	local actor = CreateAHuman("Green Dummy", "Base.rte");
	if not actor then
		self:Finish("spawn_failed");
		return;
	end

	if routeConfig.digger then
		local digger = CreateHDFirearm("Heavy Digger", "Base.rte");
		if digger then
			actor:AddInventoryItem(digger);
		end
	end

	actor.Team = Activity.TEAM_2;
	self.startPos = SceneMan:MovePointToGround(Vector(routeConfig.startX, routeConfig.snapStartY), actor.Height * 0.3, 3);
	self.goal = SceneMan:MovePointToGround(Vector(routeConfig.goalX, routeConfig.snapGoalY), actor.Height * 0.3, 3);
	actor.Pos = Vector(self.startPos.X, self.startPos.Y);

	MovableMan:AddActor(actor);
	self.actor = actor;
	self.lastActorX = actor.Pos.X;
	self.lastActorY = actor.Pos.Y;
	self.lastDist = SceneMan:ShortestDistance(actor.Pos, self.goal, false).Magnitude;

	-- Diagnostic synchronous path request. The scene marks path nodes navigable on its first Update tick,
	-- so this is issued from UpdateActivity (after that tick) instead of here in StartActivity.
	actor.AIMode = Actor.AIMODE_GOTO;
	actor:ClearAIWaypoints();
	actor:AddAISceneWaypoint(self.goal);
end

function PathBench:UpdateActivity()
	if self.finished or self.ActivityState == Activity.OVER then
		return;
	end

	self.ticks = self.ticks + 1;

	local actor = self.actor;
	if not actor or not MovableMan:IsActor(actor) or actor:IsDead() or actor.Health <= 0 then
		self:Finish("died");
		return;
	end

	-- Scene::Update marks all path nodes navigable on the first activity tick, so take the synchronous path
	-- diagnostic once on tick 2 (otherwise CalculatePath returns -1 during StartActivity on every route).
	if not self.pathDiagnosticDone and self.ticks >= 2 then
		self.pathDiagnosticDone = true;
		local nodes = SceneMan.Scene:CalculatePath(self.startPos, self.goal, actor.JumpHeight, actor.DigStrength, actor.Team);
		if nodes then
			self.pathNodes = math.floor(nodes);
		end
	end

	local pos = actor.Pos;
	self.lastActorX = pos.X;
	self.lastActorY = pos.Y;
	self.lastDist = SceneMan:ShortestDistance(pos, self.goal, false).Magnitude;

	if actor.IsWaitingOnNewMovePath then
		self.waitTicks = self.waitTicks + 1;
	end

	if self.lastDist <= 30 then
		self:Finish("arrived");
		return;
	end

	if self.ticks >= self.maxTicks then
		self:Finish("timeout");
		return;
	end
end

function PathBench:Finish(status)
	if self.finished then
		return;
	end
	self.finished = true;

	local endX = self.lastActorX;
	local endY = self.lastActorY;
	local dist = self.lastDist;
	local actor = self.actor;
	if actor and MovableMan:IsActor(actor) then
		local pos = actor.Pos;
		endX = pos.X;
		endY = pos.Y;
		dist = SceneMan:ShortestDistance(pos, self.goal, false).Magnitude;
	end

	local simMs = math.floor((self.ticks * 1000) / 60 + 0.5);
	print(string.format(
		"PATHBENCH_RESULT route=%s actor=Green Dummy ticks=%d sim_ms=%d status=%s start=%.1f,%.1f goal=%.1f,%.1f end=%.1f,%.1f dist=%.1f path_nodes=%d wait_ticks=%d",
		self.route,
		self.ticks,
		simMs,
		status,
		self.startPos.X,
		self.startPos.Y,
		self.goal.X,
		self.goal.Y,
		endX,
		endY,
		dist,
		self.pathNodes,
		self.waitTicks));

	ActivityMan:EndActivity();
end
