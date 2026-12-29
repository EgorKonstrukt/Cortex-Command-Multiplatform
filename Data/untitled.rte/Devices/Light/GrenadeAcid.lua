function Update(self)
	local eff = CreateMOPixel("Acid Glow Thing " .. math.random(3), "Untitled.rte")
	eff.Pos = self.Pos
	MovableMan:AddParticle(eff)

	if self.Fuze then
		if math.random() < (self.Fuze.ElapsedSimTimeMS / 4000) then
			local smoke = CreateMOSParticle("Longsmoke 1", "Untitled.rte")
			smoke.Pos = self.Pos + Vector(math.random() * 2, 0):RadRotate(2 * math.pi * math.random())
			smoke.Vel = self.Vel * math.random()
				+ Vector(math.random() * (self.Fuze.ElapsedSimTimeMS / 1000), 0):RadRotate(
					math.random() * (math.pi * 2)
				)
			MovableMan:AddParticle(smoke)
		end

		if self.Fuze:IsPastSimMS(3000) then
			if math.random() < 50 then
				local smoke = CreateMOSParticle("Shortsmoke 2", "Untitled.rte")
				smoke.Pos = self.Pos + Vector(math.random() * 2, 0):RadRotate(2 * math.pi * math.random())
				smoke.Vel = self.Vel * math.random()
					+ Vector(math.random() * 16, 0):RadRotate(math.random() * (math.pi * 2))
				MovableMan:AddParticle(smoke)
			end
		end

		if self.Fuze:IsPastSimMS(4000) then
			self:GibThis()
		end
	elseif self:IsActivated() then
		self.Fuze = Timer()
	end
end
