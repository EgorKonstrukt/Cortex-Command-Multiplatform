function Update(self)
	self.Sharpness = 3
	self.magx = self.Vel.X ^ 2
	self.magy = self.Vel.Y ^ 2
	self.mag = (self.magx + self.magy) ^ 0.5
	self.prop = self.mag / 90
	self.Vel = self.Vel / self.prop
end
