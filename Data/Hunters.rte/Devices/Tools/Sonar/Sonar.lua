function Update(self)
	SceneMan:RevealUnseen(self.Pos.X, self.Pos.Y, self.Team)
	self.magx = self.Vel.X ^ 2
	self.magy = self.Vel.Y ^ 2
	self.mag = (self.magx + self.magy) ^ 0.5
	self.prop = self.mag / 80
	self.Vel = self.Vel / self.prop
end
