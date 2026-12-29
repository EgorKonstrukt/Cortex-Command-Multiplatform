function Suicide(actor)
	if ToACrab(actor).RightFGLeg then
		ToACrab(actor).RightFGLeg:GibThis()
	end
	if ToACrab(actor).RightBGLeg then
		ToACrab(actor).RightBGLeg:GibThis()
	end
	if ToACrab(actor).LeftFGLeg then
		ToACrab(actor).LeftFGLeg:GibThis()
	end
	if ToACrab(actor).LeftBGLeg then
		ToACrab(actor).LeftBGLeg:GibThis()
	end
	if ToACrab(actor).Turret then
		ToACrab(actor).Turret:GibThis()
	end

	local Payload = CreateMOSRotating("Plasma Grenade Payload", "Untitled.rte")
	if Payload then
		Payload.Pos = actor.Pos
		Payload.Vel = actor.Vel
		MovableMan:AddParticle(Payload)
		Payload:GibThis()
	end

	local gib = CreateMOSRotating("Plasma Drone Payload", "Untitled.rte")
	gib.Pos = actor.Pos
	gib.Vel = actor.Vel
	MovableMan:AddParticle(gib)
	gib:GibThis()

	actor.ToDelete = true
end
