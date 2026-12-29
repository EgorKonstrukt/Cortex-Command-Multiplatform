function Create(self)
	self.turnTimer = Timer()
	self.turning = false
end

function Update(self)
	if self.Vel.Largest < 2 then
		self.turning = true

		if self.turnTimer:IsPastSimMS(500) then
			local new = CreateTDExplosive("Wrench", "Untitled.rte") --CreateHDFirearm("Wrench", "Untitled.rte");
			new.Pos = self.Pos
			new.Vel = self.Vel
			new.AngularVel = self.AngularVel
			new.RotAngle = self.RotAngle
			if self.HFlipped == false then
				new.HFlipped = false
			else
				new.HFlipped = true
			end
			MovableMan:AddParticle(new)
			self.ToDelete = true
		end
	else
		self.turnTimer:Reset()
		self.turning = false

		self.Mass = 5 + self.Vel.Largest * 1.5
		--print(self.Mass);
	end
end
