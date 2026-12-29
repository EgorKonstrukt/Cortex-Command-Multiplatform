function Create(self)
	self.amount = 25
	self.majoraxis = 2
	self.minoraxis = 6
	self.rotation = math.atan(self.Vel.Y / self.Vel.X)

	for i = 1, self.amount, 1 do
		if i > 0 then
			self.particle = CreateMOSParticle("Ellipse", "HEPP.rte")
			self.particle.Pos = Vector(
				self.Pos.X
					+ self.majoraxis * math.cos((i / self.amount) * 2 * math.pi) * math.cos(self.rotation)
					- self.minoraxis * math.sin((i / self.amount) * 2 * math.pi) * math.sin(self.rotation),
				self.Pos.Y
					+ self.majoraxis * math.cos((i / self.amount) * 2 * math.pi) * math.sin(self.rotation)
					+ self.minoraxis * math.sin((i / self.amount) * 2 * math.pi) * math.cos(self.rotation)
			)

			self.particle.Vel = Vector((self.particle.Pos.X - self.Pos.X) / 2, (self.particle.Pos.Y - self.Pos.Y) / 2)
			MovableMan:AddParticle(self.particle)
		end
	end
	self.ToDelete = true
end

function Update(self) end
