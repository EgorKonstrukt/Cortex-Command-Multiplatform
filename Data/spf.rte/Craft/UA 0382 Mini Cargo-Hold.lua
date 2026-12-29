function Update(self)
	if self.Age > 2000 and self.Vel.Magnitude < 5 then
		self.Health = 0
	end
end
