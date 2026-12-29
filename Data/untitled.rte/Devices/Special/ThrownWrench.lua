function Update(self)
	if self.armed and self.ID == self.RootID then
		local Payload = CreateMOSRotating("Thrown Wrench", "Untitled.rte")
		if Payload then
			Payload.Pos = self.Pos
			Payload.Vel = self.Vel
			Payload.RotAngle = self.RotAngle
			if self.HFlipped == false then
				Payload.HFlipped = false
				self.negativeNum = -1
			else
				Payload.HFlipped = true
				self.negativeNum = 1
			end
			Payload.AngularVel = self.Vel.Largest * self.negativeNum
			MovableMan:AddParticle(Payload)

			self.ToDelete = true
		end
	elseif self:IsActivated() then -- player pressed the button
		self.armed = true
	end
end
