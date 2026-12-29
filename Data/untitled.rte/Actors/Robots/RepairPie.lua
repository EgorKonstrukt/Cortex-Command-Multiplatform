function Repair(actor)
	local item = ToAHuman(actor).EquippedItem

	if MovableMan:IsActor(actor) then
		if actor ~= nil and item ~= nil then
			if actor.Health >= actor.MaxHealth - 1 then
				sfx = CreateAEmitter("Robot Fixed Sound")
				sfx.Pos = actor.Pos
				MovableMan:AddParticle(sfx)
			else
				actor.Health = actor.Health + item.Mass * 1.5

				actor:RemoveWounds(math.ceil(math.abs(item.Mass * 0.3)))

				if actor.Health > actor.MaxHealth - 1 then
					actor.Health = actor.MaxHealth - 1
				end

				part = CreateMOSRotating("Fixing Spark Effect")
				part.Pos = item.Pos
				MovableMan:AddParticle(part)
				part:GibThis()

				sfx = CreateAEmitter("Repair Sound")
				sfx.Pos = item.Pos
				MovableMan:AddParticle(sfx)
				item.ToDelete = true
			end
		end
	end
end
